#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/VoiceLogComponent.h"

#include "Framework/TestCaseRegistration.h"

#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestVoiceLog )

using namespace sw;

namespace
{
    /** @struct VoiceLogComponentTestAccess @brief `VoiceLogComponent` 의 비공개 값을 테스트에 엽니다. */
    struct VoiceLogComponentTestAccess
    {
        static constexpr const utf8* kPlayCountField = "_playCount";

        static uint32 getPlayCount( const VoiceLogComponent& self ) { return test::ReflectedFieldRead::read<uint32>( self, kPlayCountField ); }
    };
} // namespace

SW_TEST_CASE( VoiceLogTest, PlayCountsEveryReplayWithoutSubtitleSink )
{
    sw::GameObjectManager manager;
    sw::GameObject* const        pTerminal = manager.createGameObject( sw::hashed_string( "Terminal" ) );
    sw::VoiceLogComponent* const pLog      = pTerminal->addComponent<sw::VoiceLogComponent>();

    pLog->play();
    pLog->play();
    SW_EXPECT_EQUAL( 2u, VoiceLogComponentTestAccess::getPlayCount( *pLog ) );
}

SW_TEST_FILE_END()
