// ComponentStateCodecTest — 코덱 표: 정적 등록 길은 형식 이름으로 올라 같은 이름이 두 번 오면 거절 로그를 남기고 먼저 것을 둔다. 게임 인스턴스 길(`add`)은 이름 없이 올라 겹치지 않는다.
// 코드가 붙인 컴포넌트의 상태는 같은 차례로 다시 세운 오브젝트에서 짝을 찾는다.
#include "pch.h"

#include "Core/TestFramework/TestCaseRegistration.h"

#include "Engine/Object/Component/ComponentStableKey.h"
#include "Engine/Object/Component/ComponentStateCodec.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Serialization/Tests/HandleTargetTestComponent.h"

using namespace sw;

namespace
{
    struct ComponentStateCodecTestUtil
    {
        static constexpr const utf8* kProbeName = "ComponentStateCodecTestProbe";

        static void                write( Component& /*component*/, vector<uint8>& outBytes ) { outBytes.clear(); }
        static void                restore( Component& /*component*/, vector<uint8>&& /*bytes*/ ) {}
        static ComponentStateCodec makeCodec() { return ComponentStateCodec{ kProbeName, &SceneComponent::StaticType, &write, &restore }; }

        /** @brief `_value` 를 한 바이트로 싣습니다. */
        static void writeValue( Component& component, vector<uint8>& outBytes ) { outBytes.assign( 1, static_cast<uint8>( static_cast<HandleTargetTestComponent&>( component )._value ) ); }
        static void restoreValue( Component& component, vector<uint8>&& bytes )
        {
            if ( bytes.empty() == false )
                static_cast<HandleTargetTestComponent&>( component )._value = bytes[0];
        }

        /** @brief 실행 중 코드가 세우는 오브젝트(되살린 조종자 자리)입니다. 같은 형식 둘을 차례로 붙인다. */
        static GameObject* buildRuntimeObject( GameObjectManager& manager, vector<HandleTargetTestComponent*>& outListTarget )
        {
            GameObject* pObject = manager.createGameObject( hashed_string( "Controller" ) );
            if ( pObject == nullptr )
                return nullptr;
            outListTarget.push_back( pObject->addComponent<HandleTargetTestComponent>() );
            outListTarget.push_back( pObject->addComponent<HandleTargetTestComponent>() );
            const bool bAllAdded = outListTarget[0] != nullptr && outListTarget[1] != nullptr;
            return bAllAdded ? pObject : nullptr;
        }
    };
    using Util = ComponentStateCodecTestUtil;
} // namespace

/** @brief [ComponentStateCodecTest] `addComponent` 는 이름 · 순번에서 정한 지역 id 를 붙일 때 적는다. 같은 차례로 두 번 세우면 같고, 이름으로 만드는 길(`addComponentTo`)과도 같다 */
SW_TEST_CASE( ComponentStateCodecTest, RuntimeAddedComponentGetsSameLocalIDWhenRebuilt )
{
    GameObjectManager                  first;
    GameObjectManager                  second;
    vector<HandleTargetTestComponent*> listFirst;
    vector<HandleTargetTestComponent*> listSecond;
    SW_REQUIRE_NOT_NULL( Util::buildRuntimeObject( first, listFirst ) );
    SW_REQUIRE_NOT_NULL( Util::buildRuntimeObject( second, listSecond ) );

    SW_EXPECT_TRUE( listFirst[0]->getStoredLocalID() != 0 );
    SW_EXPECT_TRUE( listFirst[0]->getStoredLocalID() != listFirst[1]->getStoredLocalID() );
    SW_EXPECT_EQUAL( listFirst[0]->getStoredLocalID(), listSecond[0]->getStoredLocalID() );
    SW_EXPECT_EQUAL( listFirst[1]->getStoredLocalID(), listSecond[1]->getStoredLocalID() );

    GameObjectManager third;
    GameObject*       pByName = third.createGameObject( hashed_string( "Controller" ) );
    SW_REQUIRE_NOT_NULL( pByName );
    const Component* pFirstByName  = GameObject::addComponentTo<HandleTargetTestComponent>( pByName );
    const Component* pSecondByName = GameObject::addComponentTo<HandleTargetTestComponent>( pByName );
    SW_EXPECT_EQUAL( listFirst[0]->getStoredLocalID(), ComponentStableKey::getLocalID( pFirstByName ) );
    SW_EXPECT_EQUAL( listFirst[1]->getStoredLocalID(), ComponentStableKey::getLocalID( pSecondByName ) );
}

/** @brief [ComponentStateCodecTest] 실행 중 붙인 컴포넌트의 상태를 싣고 같은 차례로 다시 세운 오브젝트에 되돌리면 각자 제 짝에 든다(6b930d5ea3 의 AI 조종자 결함) */
SW_TEST_CASE( ComponentStateCodecTest, RuntimeAddedComponentStateRestoresIntoRebuiltObject )
{
    GameObjectManager                  saved;
    GameObjectManager                  rebuilt;
    vector<HandleTargetTestComponent*> listSaved;
    vector<HandleTargetTestComponent*> listRebuilt;
    GameObject*                        pSaved   = Util::buildRuntimeObject( saved, listSaved );
    GameObject*                        pRebuilt = Util::buildRuntimeObject( rebuilt, listRebuilt );
    SW_REQUIRE_NOT_NULL( pSaved );
    SW_REQUIRE_NOT_NULL( pRebuilt );
    listSaved[0]->_value = 11;
    listSaved[1]->_value = 22;

    const ComponentStateCodec codec{ "HandleTargetTestComponent", &HandleTargetTestComponent::StaticType, &Util::writeValue, &Util::restoreValue };
    SW_EXPECT_TRUE( ComponentStateCodec::add( &codec ) );
    vector<uint8> bytes;
    ComponentStateCodec::captureObject( *pSaved, bytes );
    ComponentStateCodec::restoreObject( *pRebuilt, bytes );
    ComponentStateCodec::remove( &codec );

    SW_EXPECT_FALSE( bytes.empty() );
    SW_EXPECT_EQUAL( int32{ 11 }, listRebuilt[0]->_value );
    SW_EXPECT_EQUAL( int32{ 22 }, listRebuilt[1]->_value );
}

/** @brief [ComponentStateCodecTest] 같은 형식 이름의 코덱을 정적 등록 길로 두 번 올리면 공용 겹침 로그를 남기고 거절한다. 먼저 오른 코덱이 남는다 */
SW_TEST_CASE( ComponentStateCodecTest, DuplicateTypeNameIsRejectedWithLog )
{
    SW_EXPECT_LOG( "Registration.DuplicateName" );
    const ComponentStateCodec first  = ComponentStateCodecTestUtil::makeCodec();
    const ComponentStateCodec second = ComponentStateCodecTestUtil::makeCodec();
    SW_EXPECT_TRUE( NamedEntryRegistry<ComponentStateCodec>::registerEntry( &first ) );
    SW_EXPECT_FALSE( NamedEntryRegistry<ComponentStateCodec>::registerEntry( &second ) );
    SW_EXPECT_TRUE( ComponentStateCodec::getEntries().findByName( ComponentStateCodecTestUtil::kProbeName ) == &first );
    SW_EXPECT_TRUE( ComponentStateCodec::add( &second ) ); // 게임 인스턴스 길은 이름 없이 올라 겹침을 보지 않는다
    ComponentStateCodec::remove( &second );
    NamedEntryRegistry<ComponentStateCodec>::unregisterEntry( &first );
}
