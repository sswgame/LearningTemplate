/**
 * @file IntentPlaybackDevCommands.cpp
 * @brief `IntentPlayback` 의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Console/DevCommandRegistrySubsystem.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/TagIndex.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"

#include "GameFramework/Runtime/Character/Control/Controller/IntentPlayback.h"
#include "GameFramework/Runtime/Character/Control/Controller/IntentTrackControllerComponent.h"
#include "GameFramework/Runtime/Character/Control/Intent/ControlIntentHistory.h"
#include "GameFramework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"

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

            static bool runPlay( const vector<string>& listArgument, string& outReply )
            {
                if ( listArgument.size() != 1 )
                    return false;
                GameObjectManager* pManager = findActiveManager();
                if ( pManager == nullptr )
                {
                    outReply = "intent: no active scene";
                    return true;
                }
                AbsolutePath path;
                if ( DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[0], path, outReply ) == false )
                    return true;
                vector<uint8>        bytes;
                expected<void>       loaded = FileUtil::readFile( path, bytes );
                ControlIntentHistory history;
                if ( loaded.has_value() )
                    loaded = history.loadFromBytes( bytes, path.str() );
                if ( loaded.has_value() == false )
                {
                    StringBuilder<constant::buffer::kMax256> replyBuilder;
                    replyBuilder.appendFormat( "intent: could not read '%#': %# (%#)", path.c_str(), loaded.error().message(), loaded.error().detail() );
                    outReply = string( replyBuilder.view() );
                    return true;
                }
                const uint32                             startedCount = IntentPlayback::start( *pManager, history, true, 0 );
                StringBuilder<constant::buffer::kMax256> replyBuilder;
                replyBuilder.appendFormat( "intent: playing %# track(s) from '%#'", startedCount, path.c_str() );
                outReply = string( replyBuilder.view() );
                return true;
            }
        };
    } // namespace

    // 기록 · 저장은 리플레이 기록 세션의 `replay.record` · `replay.save` 다(ReplayDevCommands.cpp). 그 파일에도 의도 트랙이 든다.
    SW_DEV_COMMAND( IntentPlay, "intent.play", "intent.play <file.swreplay>", "Replay the intent track of a .swreplay file on the pawns of the active scene", &IntentDevCommandsInternalDev::runPlay );
} // namespace sw
