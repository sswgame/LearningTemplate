#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Editor/Shell/Widget/PropertyGrid/Model/PropertyEditTarget.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/World/Object/Component/StateHashTestComponent.h"

SW_TEST_FILE_BEGIN( TestPropertyGridEditRecorder )

// PropertyGridEditRecorderTest — 인스펙터 프로퍼티 편집 구간(감사 E-7): 찍는 때는 모델의 첫 쓰기 직전이고, 단위는 (오브젝트 id, 컴포넌트 키, 프로퍼티 경로, 값 바이트)이다.
// 구간 표(`PropertyEditTransactionSet`)는 서비스를 모르므로 위젯 상태 · 쓰기 · 마감 차례를 그대로 몬다. 씬 밖 지역 매니저로 본다(되돌리기 스택 기록은 시나리오 `editor/undo_coverage` 의 길이다).

namespace
{
    struct PropertyGridEditRecorderTestInternal
    {
        /** @brief 대상 하나(경로 @p pPath)의 구간입니다 — 구간 표의 차례만 본다. */
        static sw::editor::PropertyEditTransactionSet::Transaction makeSpan( const utf8* pPath )
        {
            sw::editor::PropertyEditTransactionSet::Transaction span;
            span._listTarget.push_back( sw::editor::PropertyEditTarget{ 1, 0 } );
            span._listPath.push_back( sw::string{ pPath } );
            span._listBefore.push_back( sw::vector<uint8>{ 0 } );
            span._label = "Edit Test";
            return span;
        }

        static const sw::PropertyInfo* findPositionProperty( const sw::SceneComponent& component )
        {
            const sw::TypeInfo* pType = component.getTypeInfo();
            return pType != nullptr ? pType->findProperty( sw::hashed_string( "_localPosition" ) ) : nullptr;
        }
    };
} // namespace

/**
 * @brief [PropertyGridEditRecorderTest] 위젯을 누르기만 하고 나오면 아무것도 남지 않는다 — 결함: 활성화가 선택 전체를 찍고, 닫기는 편집했을 때뿐이라 스냅샷이 세션 끝까지 남았다
 */
SW_TEST_CASE( PropertyGridEditRecorderTest, DeactivateWithoutEditDropsPending )
{
    sw::editor::PropertyEditTransactionSet spans;
    spans.touch( 7 ); // 누른 프레임 — 쓰기가 없으니 구간도 없다
    SW_EXPECT_FALSE( spans.isHeld( 7 ) );
    sw::vector<sw::editor::PropertyEditTransactionSet::Transaction> listClosed;
    spans.collectClosed( listClosed );
    SW_EXPECT_TRUE( listClosed.empty() );
    SW_EXPECT_FALSE( spans.isHeld( 7 ) );
}

/**
 * @brief [PropertyGridEditRecorderTest] 다중 선택의 끌기 한 번은 대상마다 그 프로퍼티 하나만 찍은 구간 하나다 — 끄는 동안의 쓰기는 같은 구간을 잇고, 풀리면 마감에 닫힌다
 */
SW_TEST_CASE( PropertyGridEditRecorderTest, EditRecordsOnePropertyPerTarget )
{
    using Internal = PropertyGridEditRecorderTestInternal;
    sw::GameObjectManager      manager;
    sw::vector<sw::Component*> listComponent;
    for ( const utf8* pName : { "First", "Second", "Third" } )
    {
        sw::GameObject* pObject = manager.createGameObject( sw::hashed_string( pName ) );
        SW_REQUIRE_NOT_NULL( pObject );
        sw::SceneComponent* pScene = pObject->addComponent<sw::SceneComponent>();
        SW_REQUIRE_NOT_NULL( pScene );
        listComponent.push_back( pScene );
    }
    sw::SceneComponent*     pPrimary = static_cast<sw::SceneComponent*>( listComponent[0] );
    const sw::PropertyInfo* pProp    = Internal::findPositionProperty( *pPrimary );
    SW_REQUIRE_NOT_NULL( pProp );
    const sw::Delegate<void( sw::vector<sw::Component*>& )> collect =
        SW_DELEGATE_LAMBDA( sw::Delegate<void( sw::vector<sw::Component*>& )>, [&listComponent]( sw::vector<sw::Component*>& outList )
    { outList.insert( outList.end(), listComponent.begin(), listComponent.end() ); } );

    sw::editor::PropertyEditTransactionSet::Transaction span = sw::editor::PropertyEditTransactionSet::Transaction::captureProperty( pPrimary->getOwner(), pPrimary, *pProp, collect, "Edit Position" );
    SW_REQUIRE_EQUAL( span._listTarget.size(), size_t{ 3 } );
    SW_REQUIRE_EQUAL( span._listBefore.size(), size_t{ 3 } );
    SW_REQUIRE_EQUAL( span._listPath.size(), size_t{ 3 } );
    for ( size_t index = 0; index < listComponent.size(); ++index )
    {
        const sw::editor::PropertyEditTarget& target = span._listTarget[index];
        SW_EXPECT_EQUAL( target._objectID, listComponent[index]->getOwner().getObjectID() );
        SW_EXPECT_NOT_EQUAL( target._componentLocalID, uint64{ 0 } );
        SW_EXPECT_TRUE( span._listPath[index] == "_localPosition" );
        SW_EXPECT_FALSE( span._listBefore[index].empty() );
    }

    // 끌기: 첫 쓰기가 연 행(키 5)의 구간을 행이 활성인 프레임들이 잇고, 활성이 아닌(놓은) 프레임의 마감이 닫는다.
    sw::editor::PropertyEditTransactionSet spans;
    SW_EXPECT_FALSE( spans.isHeld( 5 ) );
    spans.open( 5, std::move( span ) ); // 첫 쓰기
    spans.touch( 5 );                   // 그 행을 그리는 동안 위젯이 활성이었다
    SW_EXPECT_TRUE( spans.isHeld( 5 ) );
    sw::vector<sw::editor::PropertyEditTransactionSet::Transaction> listClosed;
    spans.collectClosed( listClosed );
    SW_EXPECT_TRUE( listClosed.empty() );
    SW_EXPECT_TRUE( spans.isHeld( 5 ) ); // 끄는 프레임의 쓰기는 같은 구간을 잇는다
    spans.touch( 5 );
    spans.collectClosed( listClosed );
    SW_EXPECT_TRUE( listClosed.empty() );
    spans.touch( 5 ); // 멈춰 쥐고 있는 프레임 — 쓰기는 없지만 행이 활성이다
    spans.collectClosed( listClosed );
    SW_EXPECT_TRUE( listClosed.empty() );
    spans.collectClosed( listClosed ); // 놓은 프레임
    SW_REQUIRE_EQUAL( listClosed.size(), size_t{ 1 } );
    SW_EXPECT_EQUAL( listClosed[0]._listTarget.size(), size_t{ 3 } );
    SW_EXPECT_FALSE( spans.isHeld( 5 ) );
}

/**
 * @brief [PropertyGridEditRecorderTest] 되돌리기는 담아 둔 값을 모델의 쓰기 길로 쓴다 — 결함이면 `onPropertyChanged` 가 빠져 트랜스폼 캐시가 옛 월드 위치를 낸다
 */
SW_TEST_CASE( PropertyGridEditRecorderTest, UndoRestoresValueThroughModelPath )
{
    using Internal = PropertyGridEditRecorderTestInternal;
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "Mover" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::SceneComponent* pScene = pObject->addComponent<sw::SceneComponent>();
    SW_REQUIRE_NOT_NULL( pScene );
    SW_REQUIRE_NOT_NULL( Internal::findPositionProperty( *pScene ) );
    static constexpr sw::string_view kPath = "_localPosition";

    const sw::editor::PropertyEditTarget  target = sw::editor::PropertyEditTarget::make( *pObject, pScene );
    const sw::optional<sw::vector<uint8>> before = target.captureValue( *pObject, kPath );
    SW_REQUIRE_TRUE( before.has_value() );

    pScene->setLocalPosition( sw::float3{ 1.0f, 2.0f, 3.0f } );
    SW_EXPECT_NEAR( 2.0f, pScene->getWorldPosition()._y, 1.0e-5f ); // 월드 캐시를 채운다
    const sw::optional<sw::vector<uint8>> after = target.captureValue( *pObject, kPath );
    SW_REQUIRE_TRUE( after.has_value() );
    SW_EXPECT_FALSE( *after == *before );

    SW_REQUIRE_TRUE( target.applyTo( *pObject, kPath, *before ) );
    SW_EXPECT_NEAR( 0.0f, pScene->getWorldPosition()._y, 1.0e-5f );
    SW_REQUIRE_TRUE( target.applyTo( *pObject, kPath, *after ) );
    SW_EXPECT_NEAR( 2.0f, pScene->getWorldPosition()._y, 1.0e-5f );

    // 없는 컴포넌트 지역 id 는 건너뛴다(그 사이 지운 컴포넌트).
    sw::editor::PropertyEditTarget gone = target;
    gone._componentLocalID              = 0xdeadbeefull;
    SW_EXPECT_FALSE( gone.applyTo( *pObject, kPath, *before ) );
}

/**
 * @brief [PropertyGridEditRecorderTest] 컨테이너는 원소째 담겨, 개수가 같은 원소 편집도 바뀐 값이고 되돌리기 · 다시 하기가 원소를 쓴다 —
 *        결함이면 값이 원소 수 글(`[n]`)이라 원소 편집은 단계가 남지 않고 개수를 바꾼 편집은 되돌리기가 실패했다
 */
SW_TEST_CASE( PropertyGridEditRecorderTest, ContainerEditIsUndoable )
{
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "List" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    sw::StateHashTestComponent* pComponent = pObject->addComponent<sw::StateHashTestComponent>();
    SW_REQUIRE_NOT_NULL( pComponent );
    const sw::PropertyInfo&        prop  = sw::StateHashTestComponent::StaticType()->requireCodeProperty( sw::hashed_string( "_listVisited" ) );
    static constexpr sw::string_view kPath = "_listVisited";

    const sw::vector<int32> original{ 1, 2, 3 };
    for ( const sw::vector<int32>& edited : { sw::vector<int32>{ 1, 9, 3 }, sw::vector<int32>{ 1, 2, 3, 4 }, sw::vector<int32>{} } )
    {
        pComponent->_listVisited = original;
        const sw::editor::PropertyEditTransactionSet::Transaction span = sw::editor::PropertyEditTransactionSet::Transaction::captureProperty( *pObject, pComponent, prop, {}, "Edit List" );
        SW_REQUIRE_EQUAL( size_t{ 1 }, span._listTarget.size() );

        pComponent->_listVisited                          = edited;
        const sw::editor::PropertyEditTarget& target      = span._listTarget[0];
        const sw::optional<sw::vector<uint8>> after       = target.captureValue( *pObject, kPath );
        SW_REQUIRE_TRUE( after.has_value() );
        SW_EXPECT_FALSE( *after == span._listBefore[0] ); // 같으면 마감이 단계를 남기지 않는다

        SW_EXPECT_TRUE( target.applyTo( *pObject, kPath, span._listBefore[0] ) ); // 되돌리기
        SW_EXPECT_TRUE( pComponent->_listVisited == original );
        SW_EXPECT_TRUE( target.applyTo( *pObject, kPath, *after ) ); // 다시 하기
        SW_EXPECT_TRUE( pComponent->_listVisited == edited );
    }
}

/** @brief [PropertyGridEditRecorderTest] 확장 영역의 구간은 저작 칸을 담고 실행 중 컨테이너는 뺀다 — 담으면 틱이 바꾼 내용이 그 편집의 되돌리기에 섞인다 */
SW_TEST_CASE( PropertyGridEditRecorderTest, ComponentCaptureSkipsRuntimeContainers )
{
    sw::GameObjectManager manager;
    sw::GameObject*       pObject = manager.createGameObject( sw::hashed_string( "Extension" ) );
    SW_REQUIRE_NOT_NULL( pObject );
    const sw::StateHashTestComponent* pComponent = pObject->addComponent<sw::StateHashTestComponent>();
    SW_REQUIRE_NOT_NULL( pComponent );
    const sw::editor::PropertyEditTransactionSet::Transaction span = sw::editor::PropertyEditTransactionSet::Transaction::captureComponent( *pComponent, "Edit Extension" );
    SW_EXPECT_TRUE( sw::VectorUtil::contains( span._listPath, sw::string{ "_tuning" } ) );
    SW_EXPECT_FALSE( sw::VectorUtil::contains( span._listPath, sw::string{ "_listVisited" } ) );
}

/**
 * @brief [PropertyGridEditRecorderTest] 해제를 받지 못한 구간(위젯이 사라졌다)은 활성이 아닌 프레임의 마감이 닫는다 — 한 번 쓰기(팝업 · 콤보)는 그 프레임에 닫힌다
 * @details 설계는 "다음 gather" 였으나 한 그리드가 한 프레임에 대상 여럿을 모으므로(카드마다) 모으기로는 다른 카드의 활성 위젯과 가릴 수 없다 — 그리드의 프레임 끝(`endFrame`)이 닫는다.
 */
SW_TEST_CASE( PropertyGridEditRecorderTest, OrphanedSpanClosesAtFrameEnd )
{
    using Internal = PropertyGridEditRecorderTestInternal;
    sw::editor::PropertyEditTransactionSet          spans;
    sw::vector<sw::editor::PropertyEditTransactionSet::Transaction> listClosed;

    spans.open( 9, Internal::makeSpan( "_value" ) );
    spans.touch( 9 );
    spans.collectClosed( listClosed );
    SW_EXPECT_TRUE( listClosed.empty() );
    // 다음 프레임: 위젯이 그려지지 않았다(선택이 바뀌었거나 머리를 접었다).
    spans.collectClosed( listClosed );
    SW_EXPECT_EQUAL( listClosed.size(), size_t{ 1 } );
    SW_EXPECT_FALSE( spans.isHeld( 9 ) );

    // 활성 위젯 없이 쓴 편집(팝업 · 콤보 · 붙여 넣기)은 그 프레임의 마감이 닫는다. 다른 행에 쓰면 열린 구간은 바로 닫힌다 — 묶인 구간은 하나다.
    spans.open( 3, Internal::makeSpan( "_value" ) );
    spans.open( 4, Internal::makeSpan( "_other" ) );
    SW_EXPECT_FALSE( spans.isHeld( 3 ) );
    SW_EXPECT_TRUE( spans.isHeld( 4 ) );
    spans.collectClosed( listClosed );
    SW_EXPECT_EQUAL( listClosed.size(), size_t{ 2 } );
    SW_EXPECT_FALSE( spans.isHeld( 4 ) );
}

SW_TEST_FILE_END()
