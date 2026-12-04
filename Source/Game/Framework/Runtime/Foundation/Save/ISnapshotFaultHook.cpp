#include "pch.h"

#include "Game/Framework/Runtime/Foundation/Save/ISnapshotFaultHook.h"

#include "Core/Registry/RegistrationSlot.h"

namespace sw
{
    namespace
    {
        struct SnapshotFaultHookInternal
        {
            /** @brief 걸린 창구입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_REGISTRATION_SLOT( getSlot, ISnapshotFaultHook, "SnapshotFaultHook" )
        };
    } // namespace

    ISnapshotFaultHook* ISnapshotFaultHook::find()
    {
        // 선택 창구라 getDevRequired 가 아니다. GameFrameworkDev 는 매니페스트 공유 모듈이라 개발 구성에서도 빠진다(짓지 않았으면 loadSharedModule 이 건너뛰고, 테스트 자식은 keepOnly 가 뺀다).
        return SnapshotFaultHookInternal::getSlot().get();
    }

    bool ISnapshotFaultHook::attach( ISnapshotFaultHook* pFaultHook )
    {
        return SnapshotFaultHookInternal::getSlot().setLogged( pFaultHook, "Snapshot fault hook", "SnapshotFaultHook" ) == RegistrationResult::Added;
    }

    void ISnapshotFaultHook::detach( ISnapshotFaultHook* pFaultHook )
    {
        (void)SnapshotFaultHookInternal::getSlot().reset( pFaultHook );
    }
} // namespace sw
