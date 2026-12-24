#include "pch.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Runtime/Gameplay/Dialogue/VoiceLogComponent.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestVoiceLog )

SW_TEST_CASE( VoiceLogTest, PlayCountsEveryReplayWithoutSubtitleSink )
{
    sw::GameObjectManager manager;
    sw::GameObject* const        pTerminal = manager.createGameObject( sw::hashed_string( "Terminal" ) );
    sw::VoiceLogComponent* const pLog      = pTerminal->addComponent<sw::VoiceLogComponent>();

    pLog->play();
    pLog->play();
    SW_EXPECT_EQUAL( 2u, pLog->getPlayCount() );
}

SW_TEST_FILE_END()
