#include "pch.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyEditRequest.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyEditTarget.h"
#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyGridViewModel.h"

#include "Engine/World/Object/Component/CameraComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Reflection/ReflectionTestSamples.h"

SW_TEST_FILE_BEGIN( TestPropertyEditRequest )

// PropertyEditRequestTest — 인스펙터 프로퍼티 칸 편집 요청(경로 · 종류 · 새 값): 값만 들고 적용할 때 대상 인스턴스에 경로를 풀어 쓴다. 끌기는 프레임마다 요청이고
// 되돌리기는 편집 구간 하나다. 씬 밖 지역 매니저로 본다(게임 단계로 넘기기 · 스택 기록은 시나리오 `editor/undo_coverage` 의 길이다).

namespace
{
    struct PropertyEditRequestTestInternal
    {
        static sw::editor::PropertyEditRequest makeRequest( const utf8* pRoot, sw::editor::PropertyEditType type )
        {
            sw::editor::PropertyEditRequest request;
            request._path._root = sw::hashed_string( pRoot );
            request._type       = type;
            return request;
        }

        static void appendField( sw::editor::PropertyEditRequest& request, const utf8* pName )
        {
            sw::editor::PropertyEditPath::Node node{};
            node._step = sw::editor::PropertyPathStep::Field;
            node._name = sw::hashed_string( pName );
            request._path._listNode.push_back( node );
        }

        static sw::editor::PropertyEditResult apply( const sw::editor::PropertyEditRequest& request, sw::Component& component )
        {
            const sw::TypeInfo* pType = component.getTypeInfo();
            return pType != nullptr ? request.applyTo( sw::MutableObjectAddress{ &component }, *pType, sw::editor::PropertyGridViewModel::getTypeRegistry() ) : sw::editor::PropertyEditResult::Unresolved;
        }
    };
} // namespace

/**
 * @brief [PropertyEditRequestTest] 요청은 구조체 필드 경로를 대상에서 다시 풀어 쓴다 — 숫자는 허용 범위(`Max`)로 잘린다. 결함이면 행 번호에 묶인 주소로 써 모으기 뒤에 낡는다
 */
SW_TEST_CASE( PropertyEditRequestTest, NestedFieldPathIsResolvedOnApply )
{
    using Internal = PropertyEditRequestTestInternal;
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "Camera" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::CameraComponent* pCamera = pObject->addComponent<sw::CameraComponent>();
    SW_REQUIRE_NOT_NULL( pCamera );

    sw::editor::PropertyEditRequest width = Internal::makeRequest( "_renderOutput", sw::editor::PropertyEditType::SetNumber );
    Internal::appendField( width, "_renderTextureWidth" );
    width._number = 100000.0;
    SW_EXPECT_TRUE( Internal::apply( width, *pCamera ) == sw::editor::PropertyEditResult::Applied );
    SW_EXPECT_EQUAL( 8192u, pCamera->getRenderOutput()._renderTextureWidth );

    sw::editor::PropertyEditRequest shadows = Internal::makeRequest( "_renderOutput", sw::editor::PropertyEditType::SetValue );
    Internal::appendField( shadows, "_bShadows" );
    shadows._value = sw::TaskValue{ false };
    SW_EXPECT_TRUE( Internal::apply( shadows, *pCamera ) == sw::editor::PropertyEditResult::Applied );
    SW_EXPECT_FALSE( pCamera->getRenderOutput()._bShadows );
}

/**
 * @brief [PropertyEditRequestTest] 풀리지 않는 경로(없는 프로퍼티 · 구조체가 아닌 값의 필드 · 컨테이너가 아닌 값의 원소)는 아무것도 쓰지 않고 `Unresolved` 다.
 *        풀렸지만 쓰지 못한 값은 `Rejected` 다 — 게임 단계가 경로 결함만 오류로 남기려면 둘이 갈려야 한다
 */
SW_TEST_CASE( PropertyEditRequestTest, UnresolvedPathWritesNothing )
{
    using Internal = PropertyEditRequestTestInternal;
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "Camera" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::CameraComponent* pCamera = pObject->addComponent<sw::CameraComponent>();
    SW_REQUIRE_NOT_NULL( pCamera );
    const uint32 widthBefore = pCamera->getRenderOutput()._renderTextureWidth;

    sw::editor::PropertyEditRequest missing = Internal::makeRequest( "_noSuchProperty", sw::editor::PropertyEditType::SetNumber );
    missing._number                         = 1.0;
    SW_EXPECT_TRUE( Internal::apply( missing, *pCamera ) == sw::editor::PropertyEditResult::Unresolved );

    sw::editor::PropertyEditRequest fieldOfNumber = Internal::makeRequest( "_fovY", sw::editor::PropertyEditType::SetNumber );
    Internal::appendField( fieldOfNumber, "_renderTextureWidth" );
    fieldOfNumber._number = 1.0;
    SW_EXPECT_TRUE( Internal::apply( fieldOfNumber, *pCamera ) == sw::editor::PropertyEditResult::Unresolved );

    sw::editor::PropertyEditRequest elementOfStruct = Internal::makeRequest( "_renderOutput", sw::editor::PropertyEditType::SetNumber );
    sw::editor::PropertyEditPath::Node element{};
    element._step    = sw::editor::PropertyPathStep::Element;
    element._ordinal = 0;
    elementOfStruct._path._listNode.push_back( element );
    elementOfStruct._number = 1.0;
    SW_EXPECT_TRUE( Internal::apply( elementOfStruct, *pCamera ) == sw::editor::PropertyEditResult::Unresolved );
    SW_EXPECT_EQUAL( widthBefore, pCamera->getRenderOutput()._renderTextureWidth );

    sw::editor::PropertyEditRequest numberOnStruct = Internal::makeRequest( "_renderOutput", sw::editor::PropertyEditType::SetNumber );
    numberOnStruct._number                         = 1.0;
    SW_EXPECT_TRUE( Internal::apply( numberOnStruct, *pCamera ) == sw::editor::PropertyEditResult::Rejected );
}

/**
 * @brief [PropertyEditRequestTest] 맵 항목 지우기는 그린 프레임의 키 글로 찾는다 — 적용 전에 순회 차례가 바뀌어도 그 키를 지우고, 없는 키는 `Rejected` 다.
 *        결함이면 순번으로 지워 다른 항목이 사라지고, 결과를 버려 실패도 true 였다
 */
SW_TEST_CASE( PropertyEditRequestTest, MapEntryIsRemovedByKeyText )
{
    using Internal = PropertyEditRequestTestInternal;
    sw::ComplexData data;
    data._mapStat["a"]        = 1;
    data._mapStat["b"]        = 2;
    data._mapStat["c"]        = 3;
    const sw::TypeInfo* pType = sw::ComplexData::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::PropertyInfo* pProp = pType->findProperty( sw::hashed_string( "_mapStat" ) );
    SW_REQUIRE_NOT_NULL( pProp );

    sw::editor::PropertyEditRequest remove = Internal::makeRequest( "_mapStat", sw::editor::PropertyEditType::RemoveMapEntry );
    SW_REQUIRE_TRUE( sw::editor::PropertyEditRequest::tryGetMapKeyText( *pProp, &data._mapStat, 1, remove._text ) ); // UI 프레임의 1 번째 = "b"
    data._mapStat["0"] = 0;                                                                                           // 적용 전에 앞에 항목이 끼어 순번이 밀린다

    const sw::TypeRegistry& registry = sw::editor::PropertyGridViewModel::getTypeRegistry();
    SW_EXPECT_TRUE( remove.applyTo( sw::MutableObjectAddress{ &data }, *pType, registry ) == sw::editor::PropertyEditResult::Applied );
    SW_EXPECT_FALSE( sw::ContainerUtil::contains( data._mapStat, sw::string{ "b" } ) );
    SW_EXPECT_TRUE( sw::ContainerUtil::contains( data._mapStat, sw::string{ "a" } ) );
    SW_EXPECT_EQUAL( size_t{ 3 }, data._mapStat.size() );
    SW_EXPECT_TRUE( remove.applyTo( sw::MutableObjectAddress{ &data }, *pType, registry ) == sw::editor::PropertyEditResult::Rejected ); // 이미 없다
}

/**
 * @brief [PropertyEditRequestTest] 맵 값 경로 마디도 키 글로 가리킨다 — 적용 전에 앞에 항목이 끼어도 그 키의 값을 쓰고, 없는 키는 `Unresolved` 다.
 *        결함이면 순번으로 찾아 다른 키의 값을 고쳤다
 */
SW_TEST_CASE( PropertyEditRequestTest, MapValuePathIsResolvedByKeyText )
{
    using Internal = PropertyEditRequestTestInternal;
    sw::ComplexData data;
    data._mapStat["a"]        = 1;
    data._mapStat["b"]        = 2;
    const sw::TypeInfo* pType = sw::ComplexData::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::PropertyInfo* pProp = pType->findProperty( sw::hashed_string( "_mapStat" ) );
    SW_REQUIRE_NOT_NULL( pProp );

    sw::editor::PropertyEditRequest set = Internal::makeRequest( "_mapStat", sw::editor::PropertyEditType::SetText );
    sw::editor::PropertyEditPath::Node node{};
    node._step = sw::editor::PropertyPathStep::MapValue;
    SW_REQUIRE_TRUE( sw::editor::PropertyEditRequest::tryGetMapKeyText( *pProp, &data._mapStat, 1, node._keyText ) ); // UI 프레임의 1 번째 = "b"
    set._path._listNode.push_back( node );
    set._text          = "7";
    data._mapStat["0"] = 0; // 적용 전에 앞에 항목이 끼어 순번이 밀린다

    const sw::TypeRegistry& registry = sw::editor::PropertyGridViewModel::getTypeRegistry();
    SW_EXPECT_TRUE( set.applyTo( sw::MutableObjectAddress{ &data }, *pType, registry ) == sw::editor::PropertyEditResult::Applied );
    SW_EXPECT_EQUAL( 7, data._mapStat[sw::string{ "b" }] );
    SW_EXPECT_EQUAL( 1, data._mapStat[sw::string{ "a" }] );

    set._path._listNode[0]._keyText = "missing";
    SW_EXPECT_TRUE( set.applyTo( sw::MutableObjectAddress{ &data }, *pType, registry ) == sw::editor::PropertyEditResult::Unresolved );
}

/**
 * @brief [PropertyEditRequestTest] 요청 하나를 다른 대상에 입히면(다중 선택) 키 원소는 원소 글로 찾고, 비트 플래그는 만진 비트만, 기본값 되돌리기는 그 대상의 기본값을 쓴다.
 *        결함이면 주 대상의 순번 · 플래그 전체 · 기본값이 다른 대상에 들어갔다
 */
SW_TEST_CASE( PropertyEditRequestTest, RequestKeepsOtherTargetsOwnParts )
{
    using Internal                    = PropertyEditRequestTestInternal;
    const sw::TypeRegistry& registry = sw::editor::PropertyGridViewModel::getTypeRegistry();

    // 키 원소 — 주 대상의 0 번째 "b" 를 지운다. 다른 대상의 0 번째는 "a" 다.
    sw::ContainerShapeSubject primary;
    sw::ContainerShapeSubject other;
    primary._uniqueTag.insert( sw::string{ "b" } );
    primary._uniqueTag.insert( sw::string{ "c" } );
    other._uniqueTag.insert( sw::string{ "a" } );
    other._uniqueTag.insert( sw::string{ "b" } );
    const sw::TypeInfo* pShapeType = sw::ContainerShapeSubject::StaticType();
    SW_REQUIRE_NOT_NULL( pShapeType );
    const sw::PropertyInfo* pTagProp = pShapeType->findProperty( sw::hashed_string( "_uniqueTag" ) );
    SW_REQUIRE_NOT_NULL( pTagProp );
    sw::editor::PropertyEditRequest remove = Internal::makeRequest( "_uniqueTag", sw::editor::PropertyEditType::RemoveKeyedElement );
    SW_REQUIRE_TRUE( sw::editor::PropertyEditRequest::tryGetElementText( *pTagProp, &primary._uniqueTag, 0, remove._elementText ) );
    SW_EXPECT_TRUE( remove.applyTo( sw::MutableObjectAddress{ &other }, *pShapeType, registry ) == sw::editor::PropertyEditResult::Applied );
    SW_EXPECT_EQUAL( size_t{ 1 }, other._uniqueTag.count( sw::string{ "a" } ) );
    SW_EXPECT_EQUAL( size_t{ 0 }, other._uniqueTag.count( sw::string{ "b" } ) );

    // 비트 플래그 — B 비트만 켠 요청은 다른 대상의 A · C 를 그대로 둔다.
    sw::ComplexData     flags;
    const sw::TypeInfo* pDataType = sw::ComplexData::StaticType();
    SW_REQUIRE_NOT_NULL( pDataType );
    sw::editor::PropertyEditRequest check = Internal::makeRequest( "_flags", sw::editor::PropertyEditType::SetEnum );
    check._integer                        = static_cast<int64>( sw::DummyBitFlag::OptionB );
    check._changeMask                     = static_cast<uint64>( sw::DummyBitFlag::OptionB );
    SW_EXPECT_TRUE( check.applyTo( sw::MutableObjectAddress{ &flags }, *pDataType, registry ) == sw::editor::PropertyEditResult::Applied );
    SW_EXPECT_EQUAL( static_cast<int64>( 7 ), static_cast<int64>( flags._flags ) );

    // 기본값 되돌리기 — 값은 요청이 아니라 적용할 때 받은 그 대상의 기본 인스턴스에서 온다.
    sw::ComplexData defaults;
    defaults._title = "PrefabTitle";
    sw::editor::PropertyEditRequest reset = Internal::makeRequest( "_title", sw::editor::PropertyEditType::ResetToDefault );
    SW_EXPECT_TRUE( reset.applyTo( sw::MutableObjectAddress{ &flags }, *pDataType, registry, sw::ObjectAddress{ &defaults } ) == sw::editor::PropertyEditResult::Applied );
    SW_EXPECT_TRUE( flags._title == "PrefabTitle" );
}

/**
 * @brief [PropertyEditRequestTest] 컨테이너의 기본값 되돌리기는 기본 인스턴스의 원소를 그대로 옮긴다(빈 기본값이면 비운다) —
 *        결함이면 기본값을 원소 수 글(`[n]`)로 옮겨 되읽지 못하고 단추가 늘 실패했다
 */
SW_TEST_CASE( PropertyEditRequestTest, ContainerResetsToTheDefaultElements )
{
    using Internal                   = PropertyEditRequestTestInternal;
    const sw::TypeRegistry& registry = sw::editor::PropertyGridViewModel::getTypeRegistry();
    const sw::TypeInfo*     pType    = sw::ComplexData::StaticType();
    SW_REQUIRE_NOT_NULL( pType );
    sw::ComplexData defaults;
    defaults._listScore = { 4, 5 };
    defaults._mapStat.clear();
    defaults._mapStat["hp"] = 10;
    sw::ComplexData edited;
    edited._listScore       = { 1, 2, 3 };
    edited._mapStat["hp"]   = 99;
    edited._mapStat["mana"] = 7;

    for ( const utf8* pRoot : { "_listScore", "_mapStat" } )
    {
        const sw::editor::PropertyEditRequest reset = Internal::makeRequest( pRoot, sw::editor::PropertyEditType::ResetToDefault );
        SW_EXPECT_TRUE( reset.applyTo( sw::MutableObjectAddress{ &edited }, *pType, registry, sw::ObjectAddress{ &defaults } ) == sw::editor::PropertyEditResult::Applied );
    }
    SW_EXPECT_TRUE( edited._listScore == defaults._listScore );
    SW_EXPECT_EQUAL( size_t{ 1 }, edited._mapStat.size() );
    SW_EXPECT_EQUAL( 10, edited._mapStat["hp"] );

    defaults._listScore.clear();
    const sw::editor::PropertyEditRequest resetToEmpty = Internal::makeRequest( "_listScore", sw::editor::PropertyEditType::ResetToDefault );
    SW_EXPECT_TRUE( resetToEmpty.applyTo( sw::MutableObjectAddress{ &edited }, *pType, registry, sw::ObjectAddress{ &defaults } ) == sw::editor::PropertyEditResult::Applied );
    SW_EXPECT_TRUE( edited._listScore.empty() );
}

/**
 * @brief [PropertyEditRequestTest] 활성 씬도 미리보기 씬도 아닌 매니저의 오브젝트는 씬 키가 없다(nullopt) — 키로 대상을 찾지 않는다.
 *        결함이면 "없음" 이 0 으로 와 활성 씬 키와 같아, 되돌리기가 활성 씬에서 같은 id 의 다른 오브젝트를 찾았다
 */
SW_TEST_CASE( PropertyEditRequestTest, ObjectOutsideKnownScenesHasNoSceneKey )
{
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "Loose" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    const sw::optional<sw::SceneKey> sceneKey = sw::editor::PropertyEditTarget::findSceneKey( *pObject );
    SW_EXPECT_FALSE( sceneKey.has_value() );
    const sw::editor::PropertyEditTarget target = sw::editor::PropertyEditTarget::make( *pObject, nullptr );
    SW_EXPECT_TRUE( target.findObject( sceneKey ) == nullptr );
}

/**
 * @brief [PropertyEditRequestTest] 끌기는 프레임마다 요청이고 되돌리기는 한 단계다 — 구간은 첫 요청 전에 한 번 찍고, 놓은 프레임에 닫혀 처음 값 → 마지막 값 하나를 남긴다.
 *        그 단계의 되돌리기 · 다시 하기는 담아 둔 값을 모델의 쓰기 길로 쓴다
 */
SW_TEST_CASE( PropertyEditRequestTest, DragIsOneUndoStep )
{
    using Internal = PropertyEditRequestTestInternal;
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "Mover" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::SceneComponent* pScene = pObject->addComponent<sw::SceneComponent>();
    SW_REQUIRE_NOT_NULL( pScene );
    const sw::TypeInfo* pType = pScene->getTypeInfo();
    SW_REQUIRE_NOT_NULL( pType );
    const sw::PropertyInfo* pProp = pType->findProperty( sw::hashed_string( "_localPosition" ) );
    SW_REQUIRE_NOT_NULL( pProp );
    static constexpr sw::string_view kPath = "_localPosition";
    static constexpr uint64          kKey  = 11;

    // 첫 요청 직전에 구간을 연다(`PropertyGridViewModel::ensureEditSpan` 와 같은 차례).
    sw::editor::PropertyEditTransactionSet spans;
    spans.open( kKey, sw::editor::PropertyEditTransactionSet::Transaction::captureProperty( *pObject, pScene, *pProp, {}, "Edit Position" ) );
    sw::vector<sw::editor::PropertyEditTransactionSet::Transaction> listClosed;
    for ( const float32 x : { 1.0f, 2.0f, 3.0f } )
    {
        sw::editor::PropertyEditRequest drag = Internal::makeRequest( "_localPosition", sw::editor::PropertyEditType::SetValue );
        drag._value                          = sw::TaskValue{
            sw::float3{ x, 0.0f, 0.0f }
        };
        SW_EXPECT_TRUE( Internal::apply( drag, *pScene ) == sw::editor::PropertyEditResult::Applied );
        SW_EXPECT_TRUE( spans.isHeld( kKey ) ); // 끄는 프레임의 요청은 구간을 다시 찍지 않는다
        spans.touch( kKey );
        spans.collectClosed( listClosed );
        SW_EXPECT_TRUE( listClosed.empty() );
    }
    spans.collectClosed( listClosed ); // 놓은 프레임
    SW_REQUIRE_EQUAL( listClosed.size(), size_t{ 1 } );
    const sw::editor::PropertyEditTransactionSet::Transaction& span = listClosed[0];
    SW_REQUIRE_EQUAL( span._listTarget.size(), size_t{ 1 } );

    const sw::editor::PropertyEditTarget& target = span._listTarget[0];
    const sw::optional<sw::vector<uint8>> after  = target.captureValue( *pObject, kPath );
    SW_REQUIRE_TRUE( after.has_value() );
    SW_EXPECT_FALSE( *after == span._listBefore[0] ); // 처음 값 → 마지막 값 한 쌍

    SW_REQUIRE_TRUE( target.applyTo( *pObject, kPath, span._listBefore[0] ) ); // 되돌리기
    SW_EXPECT_NEAR( 0.0f, pScene->getLocalPosition()._x, 1.0e-5f );
    SW_REQUIRE_TRUE( target.applyTo( *pObject, kPath, *after ) ); // 다시 하기
    SW_EXPECT_NEAR( 3.0f, pScene->getLocalPosition()._x, 1.0e-5f );
}

SW_TEST_FILE_END()
