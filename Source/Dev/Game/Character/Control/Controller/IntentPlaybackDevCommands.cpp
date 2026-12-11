/**
 * @file IntentPlaybackDevCommands.cpp
 * @brief `IntentPlayback` 의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/TagIndex.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Controller/IntentPlayback.h"
#include "Game/Framework/Runtime/Character/Control/Controller/IntentTrackControllerComponent.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntentHistory.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

namespace sw
{
    namespace
    {
        struct IntentDevCommandsInternalDev
        {
            static GameObjectManager* findActiveManager()
            {
                SceneSubsystem* pSceneManager = game::findSubsystem<SceneSubsystem>();
                if ( pSceneManager == nullptr )
                    return nullptr;
                Scene* pScene = pSceneManager->getActiveScene();
                return pScene != nullptr ? pScene->getObjectManager() : nullptr;
            }

            static DevCommandResult runPlay( const vector<string>& listArgument )
            {
                if ( listArgument.size() != 1 )
                    return DevCommandFailure::invalidArguments();
                GameObjectManager* pManager = findActiveManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::make( "intent: no active scene" );
                const expected<AbsolutePath, DevCommandFailure> readPath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[0] );
                if ( readPath.has_value() == false )
                    return DevCommandFailure::make( readPath.error()._reason );
                const AbsolutePath&  path = *readPath;
                vector<uint8>        bytes;
                expected<void>       loaded = FileUtil::readFile( path, bytes );
                ControlIntentHistory history;
                if ( loaded.has_value() )
                    loaded = history.loadFromBytes( bytes, path.str() );
                if ( loaded.has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "intent: could not read '%#': %# (%#)", path.c_str(), loaded.error().message(), loaded.error().detail() );
                    return DevCommandFailure::make( replyBuilder.view() );
                }
                const uint32                             startedCount = IntentPlayback::start( *pManager, history, true, 0 );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "intent: playing %# track(s) from '%#'", startedCount, path.c_str() );
                if ( startedCount == 0 ) // 맞는 폰이 하나도 없으면 튼 것이 없다(건너뛴 트랙은 IntentPlayback 이 남겼다)
                    return DevCommandFailure::make( replyBuilder.view() );
                return DevCommandReply::ok( string( replyBuilder.view() ) );
            }
        };
    } // namespace

    // 기록 · 저장은 리플레이 기록 세션이 한다(시나리오 `<ReplayStartRecording>` · `<ReplayStopRecording>`, 명령줄 `-replayRecord`). 그 파일에도 의도 트랙이 든다.
    SW_DEV_COMMAND( IntentPlay, "intent.play", "intent.play <file.swreplay>", "Replay the intent track of a .swreplay file on the pawns of the active scene", &IntentDevCommandsInternalDev::runPlay );
} // namespace sw
