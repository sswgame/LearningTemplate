#include "pch.h"

#include "Game/Framework/Runtime/Foundation/Flow/IGameInstanceClientHook.h"

#include "Core/Registry/RegistrationSlot.h"

namespace sw
{
    namespace
    {
        struct GameInstanceClientHookInternal
        {
            /** @brief 걸린 창구입니다(이미지에 하나 — 둘째는 거절). 함수 정적이라 등록자의 정적 초기화 순서와 무관하다. */
            static SW_DEFINE_REGISTRATION_SLOT( getSlot, IGameInstanceClientHook, "GameInstanceClientHook" )
        };
    } // namespace

    IGameInstanceClientHook* IGameInstanceClientHook::find()
    {
        // 선택 창구라 getDevRequired 가 아니다. 전용 서버 개발 구성은 Game/Framework/Client 를 짓지 않아 비어 있다.
        return GameInstanceClientHookInternal::getSlot().get();
    }

    bool IGameInstanceClientHook::attach( IGameInstanceClientHook* pHook )
    {
        return GameInstanceClientHookInternal::getSlot().setLogged( pHook, "Game instance client hook", "GameInstanceClientHook" ) == RegistrationResult::Added;
    }

    void IGameInstanceClientHook::detach( IGameInstanceClientHook* pHook )
    {
        (void)GameInstanceClientHookInternal::getSlot().reset( pHook );
    }
} // namespace sw
