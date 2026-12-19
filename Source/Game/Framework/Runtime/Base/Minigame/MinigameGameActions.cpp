#include "pch.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Behavior/ActionRegistry.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief `minigame.preload` 의 칸입니다(`minigame.preload(pixeltown)`). */
    REFLECT()
    struct MinigamePreloadActionParams
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Minigame whose map files are read ahead (<pack>/minigames/<name>.minigame.xml)" )
        hashed_string _minigame{};
    };

    namespace
    {
        struct MinigameGameActionsInternal
        {
            /**
             * @brief 미니게임 @p params 의 맵이 쓸 파일을 미리 읽게 합니다(`MinigameSubsystem::preload`). 들어가지는 않는다 — 지나쳐도 게임 상태가 바뀌지 않는다.
             * @details 언리얼 스트리밍 볼륨 · 레벨 프리스트리밍, 유니티 `Addressables.DownloadDependenciesAsync` 를 문 앞 볼륨에서 부르는 자리다. 파일 읽기는 화면 · 저장 장치의 일이라 월드마다 한다(서버 판정을 보지 않는다).
             *          게임 인스턴스(흐름)가 없거나 정의를 못 읽으면 실패라 볼륨은 발동한 것으로 치지 않는다.
             */
            static ActionResult runPreload( ActionContext& context, const MinigamePreloadActionParams& params )
            {
                (void)context;
                MinigameSubsystem* const pFlow = game::findSubsystem<MinigameSubsystem>();
                if ( pFlow == nullptr || pFlow->preload( params._minigame.view() ) == false )
                    return ActionResult::Failed;
                return ActionResult::Succeeded;
            }
        };
    } // namespace

    SW_GAME_ACTION( MinigamePreload, "minigame.preload", MinigamePreloadActionParams, &MinigameGameActionsInternal::runPreload );
} // namespace sw

#include "MinigameGameActions.cpp.gen.inl"
