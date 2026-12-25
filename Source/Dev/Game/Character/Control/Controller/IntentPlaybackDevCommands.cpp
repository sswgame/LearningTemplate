/**
 * @file IntentPlaybackDevCommands.cpp
 * @brief `IntentPlayback` 의 개발 명령입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/TagIndex.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Runtime/Character/Control/Controller/IntentPlayback.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntentHistory.h"

namespace sw
{
    namespace
    {
        struct IntentPlaybackDevCommandsInternal
        {
            static DevCommandResult runPlay( const vector<string>& listArgument )
            {
                GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return DevCommandFailure::noActiveScene();
                const expected<AbsolutePath, DevCommandFailure> readPath = DevCommandRegistrySubsystem::readDiskPathArgument( listArgument[0] );
                if ( readPath.has_value() == false )
                    return DevCommandFailure::make( readPath.error() );
                const AbsolutePath&  path = *readPath;
                vector<uint8>        bytes;
                expected<void>       loaded = FileUtil::readFile( path, bytes );
                ControlIntentHistory history;
                if ( loaded.has_value() )
                    loaded = history.loadFromBytes( bytes, path.str() );
                if ( loaded.has_value() == false )
                    return DevCommandFailure::makeFormat( "intent: could not read '%#': %#", path.c_str(), loaded.error() );
                const uint32 startedCount = IntentPlayback::start( *pManager, history, true, 0 );
                // 맞는 폰이 하나도 없으면 튼 것이 없다(건너뛴 트랙은 IntentPlayback 이 남겼다)
                return DevCommandReply::okOrFailureFormat( startedCount > 0, "intent: playing %# track(s) from '%#'", startedCount, path.c_str() );
            }
        };
    } // namespace

    // 기록 · 저장은 리플레이 기록 세션이 한다(시나리오 `<ReplayStartRecording>` · `<ReplayStopRecording>`, 명령줄 `-replayRecord`). 그 파일에도 의도 트랙이 든다.
    SW_DEV_COMMAND( IntentPlay, "intent.play", "intent.play <file.swreplay>", "Replay the intent track of a .swreplay file on the pawns of the active scene", &IntentPlaybackDevCommandsInternal::runPlay );
} // namespace sw
