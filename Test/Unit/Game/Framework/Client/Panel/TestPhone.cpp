#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/Panel/PhoneComponent.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestPhone )

using namespace sw;

namespace
{
    /** @struct PhoneComponentTestAccess @brief `PhoneComponent` 의 비공개 값을 테스트에 엽니다. */
    struct PhoneComponentTestAccess
    {
        static constexpr const utf8* kCallCountField = "_callCount";

        static int32 getCallCount( const PhoneComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kCallCountField ); }
    };
} // namespace

SW_TEST_CASE( Phone, UnknownContactIsNotCalled )
{
    sw::GameObjectManager manager;
    sw::PhoneComponent*   pPhone = manager.createGameObject( sw::hashed_string( "Player" ) )->addComponent<sw::PhoneComponent>();
    SW_EXPECT_FALSE( pPhone->callContact( 0 ) );
    SW_EXPECT_FALSE( pPhone->callContact( -1 ) );
    SW_EXPECT_EQUAL( PhoneComponentTestAccess::getCallCount( *pPhone ), 0 );
}

SW_TEST_FILE_END()
