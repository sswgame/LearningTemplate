#include "pch.h"

#include "Game/Framework/Runtime/Character/Replay/IReplayOtherBuildHook.h"

// 개발 구성에만 있다(GameFrameworkDev 모듈, 매니페스트가 배포에서 끈다). 배포에는 이 모듈이 없어 창구가 없고 다른 빌드의 기록을 거절한다.
namespace sw
{
    namespace
    {
        /** @brief 다른 빌드의 기록을 늘 받습니다. 갈라지면 재생기가 틱마다 견주는 상태 해시가 잡는다(`Replay.Diverged`). */
        class ReplayOtherBuildHook final : public IReplayOtherBuildHook
        {
        public:
            bool shouldReadOtherBuild() const override { return true; }
        };

        const ReplayOtherBuildHook             s_replayOtherBuildHook{};
        const IReplayOtherBuildHook::Registrar s_replayOtherBuildHookRegistrar{ &s_replayOtherBuildHook };
    } // namespace
} // namespace sw
