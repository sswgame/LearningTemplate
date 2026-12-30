#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Client/View/RadioComponent.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestRadio )
using namespace sw;

namespace
{
    /** @struct RadioComponentTestAccess @brief `RadioComponent` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RadioComponentTestAccess
    {
        static constexpr const utf8* kComputeNextStation = "computeNextStation";

        static int32 computeNextStation( int32 station, int32 stationCount ) { return test::ReflectedMethod<int32( int32, int32 )>::callStatic<RadioComponent>( kComputeNextStation, station, stationCount ); }

        static constexpr const utf8* kStationField = "_station";

        static int32 getStation( const RadioComponent& self ) { return test::ReflectedFieldRead::read<int32>( self, kStationField ); }
    };
} // namespace

SW_TEST_CASE( Radio, DialWithoutStationsStaysOff )
{
    sw::GameObjectManager manager;
    sw::RadioComponent*   pRadio = manager.createGameObject( sw::hashed_string( "Player" ) )->addComponent<sw::RadioComponent>();
    pRadio->turnDial();
    SW_EXPECT_EQUAL( RadioComponentTestAccess::getStation( *pRadio ), 0 );
}

SW_TEST_CASE( Radio, DialWrapsBackToOffAfterTheLastStation )
{
    SW_EXPECT_EQUAL( RadioComponentTestAccess::computeNextStation( 0, 4 ), 1 );
    SW_EXPECT_EQUAL( RadioComponentTestAccess::computeNextStation( 3, 4 ), 4 );
    SW_EXPECT_EQUAL( RadioComponentTestAccess::computeNextStation( 4, 4 ), 0 );
}

SW_TEST_FILE_END()
