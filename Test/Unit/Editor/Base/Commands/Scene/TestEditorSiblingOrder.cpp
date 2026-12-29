#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorSiblingOrder.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::editor
{
    /** @struct EditorSiblingOrderTestAccess @brief `EditorSiblingOrder` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorSiblingOrderTestAccess
    {
        static void planKeys( const vector<GameObject*>& siblings, size_t movedPosition, vector<EditorSiblingOrder::SiblingOrderEdit>& outEdits ) { EditorSiblingOrder::planKeys( siblings, movedPosition, outEdits ); }
    };
} // namespace sw::editor

SW_TEST_FILE_BEGIN( TestEditorSiblingOrder )

// EditorSiblingOrderTest — 형제 옮기기가 정하는 키(분수 색인, 설계 E-6). 씬 밖의 지역 매니저로 키 계획만 본다(기록 · 되돌리기는 editor/hierarchy_order 시나리오).

namespace
{
    struct EditorSiblingOrderTestInternal
    {
        /** @brief 목록에서 @p pObject 를 빼 @p position 에 다시 넣는다(끌어 놓기가 짓는 목록). */
        static void moveInList( sw::vector<sw::GameObject*>& inoutList, sw::GameObject* pObject, size_t position )
        {
            for ( size_t index = 0; index < inoutList.size(); ++index )
            {
                if ( inoutList[index] == pObject )
                {
                    inoutList.erase( inoutList.begin() + static_cast<ptrdiff_t>( index ) );
                    break;
                }
            }
            inoutList.insert( inoutList.begin() + static_cast<ptrdiff_t>( position ), pObject );
        }

        static void applyEdits( const sw::vector<sw::editor::EditorSiblingOrder::SiblingOrderEdit>& edits )
        {
            for ( const sw::editor::EditorSiblingOrder::SiblingOrderEdit& edit : edits )
            {
                edit._pObject->setSiblingOrder( edit._key );
            }
        }
    };
} // namespace

/**
 * @brief [EditorSiblingOrderTest] 틈을 둔 형제 사이로 옮기면 옮긴 오브젝트 하나의 키만 바뀐다 — 되돌리기 기록도 (id, 키) 한 쌍이다
 */
SW_TEST_CASE( EditorSiblingOrderTest, MoveRecordsOneObject )
{
    using Order    = sw::editor::EditorSiblingOrder;
    using Internal = EditorSiblingOrderTestInternal;
    sw::GameObjectManager       manager;
    sw::vector<sw::GameObject*> siblings;
    for ( const utf8* pName : { "A", "B", "C", "D" } )
    {
        sw::GameObject* pObject = manager.createGameObject( sw::hashed_string( pName ) );
        SW_REQUIRE_NOT_NULL( pObject );
        pObject->setSiblingOrder( static_cast<uint32>( siblings.size() + 1 ) * sw::editor::SiblingOrderKey::kAppendStep );
        siblings.push_back( pObject );
    }
    sw::GameObject* pMoved = siblings[3];
    Internal::moveInList( siblings, pMoved, 1 ); // D 를 A 뒤로

    sw::vector<Order::SiblingOrderEdit> edits;
    sw::editor::EditorSiblingOrderTestAccess::planKeys( siblings, 1, edits );
    SW_REQUIRE_EQUAL( static_cast<uint32>( edits.size() ), 1u );
    SW_EXPECT_TRUE( edits[0]._pObject == pMoved );
    Internal::applyEdits( edits );

    sw::vector<sw::GameObject*> sortedList = siblings;
    Order::sortSiblings( sortedList );
    SW_EXPECT_TRUE( sortedList == siblings ); // 키 순서가 끌어 놓은 순서다

    sw::editor::EditorSiblingOrderTestAccess::planKeys( siblings, 1, edits ); // 이미 그 자리면 바꿀 것이 없다
    SW_EXPECT_TRUE( edits.empty() );
}

/**
 * @brief [EditorSiblingOrderTest] 키가 모두 같은 옛 씬은 오브젝트 id 순이다 — 옮기면 그 부모의 형제만 다시 펴고 나머지의 상대 순서는 그대로다
 */
SW_TEST_CASE( EditorSiblingOrderTest, TiesKeepObjectIDOrder )
{
    using Order    = sw::editor::EditorSiblingOrder;
    using Internal = EditorSiblingOrderTestInternal;
    sw::GameObjectManager       manager;
    sw::vector<sw::GameObject*> siblings;
    for ( const utf8* pName : { "A", "B", "C" } )
    {
        sw::GameObject* pObject = manager.createGameObject( sw::hashed_string( pName ) );
        SW_REQUIRE_NOT_NULL( pObject );
        siblings.push_back( pObject ); // 키 0 — 옛 씬
    }
    sw::vector<sw::GameObject*> sortedList = siblings;
    Order::sortSiblings( sortedList );
    SW_EXPECT_TRUE( sortedList == siblings ); // 같은 키는 만든 순서(오브젝트 id 순)

    sw::GameObject* pMoved = siblings[2];
    Internal::moveInList( siblings, pMoved, 0 ); // C 를 맨 앞으로
    sw::vector<Order::SiblingOrderEdit> edits;
    sw::editor::EditorSiblingOrderTestAccess::planKeys( siblings, 0, edits );
    SW_EXPECT_EQUAL( static_cast<uint32>( edits.size() ), 3u ); // 같은 키 사이에는 틈이 없다 — 다시 편다
    Internal::applyEdits( edits );
    sortedList = siblings;
    Order::sortSiblings( sortedList );
    SW_EXPECT_TRUE( sortedList == siblings ); // C, A, B
}

SW_TEST_FILE_END()
