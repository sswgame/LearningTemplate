#include "pch.h"

#include "Game/Framework/Runtime/Character/Replay/IReplayOtherBuildHook.h"

#include "Core/Registry/RegistrationSlot.h"

namespace sw
{
    namespace
    {
        struct IReplayOtherBuildHookInternal
        {
            /** @brief 걸린 창구입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_REGISTRATION_SLOT( getSlot, const IReplayOtherBuildHook, "ReplayOtherBuildHook" )
        };
    } // namespace

    const IReplayOtherBuildHook* IReplayOtherBuildHook::find()
    {
        // 선택 창구라 getDevRequired 가 아니다(`ISnapshotFaultHook::find` 와 같은 까닭). 없으면 다른 빌드의 기록을 거절한다.
        return IReplayOtherBuildHookInternal::getSlot().get();
    }

    Subscription IReplayOtherBuildHook::subscribe( const IReplayOtherBuildHook* pOtherBuildHook )
    {
        return IReplayOtherBuildHookInternal::getSlot().bind( pOtherBuildHook, "Replay other-build hook" );
    }
} // namespace sw
