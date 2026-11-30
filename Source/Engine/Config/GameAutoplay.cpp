#include "pch.h"

#include "Engine/Config/GameAutoplay.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Config/IGameAutoplayQuery.h"
#include "Engine/Foundation/EngineSubsystemRegistration.h"
#include "Engine/Foundation/EngineSubsystems.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( GameAutoplayRegistration::getEntries, const GameAutoplayRegistration, "GameAutoplayRegistry", RegistrationOrder::Insertion, true )
} // namespace sw

namespace sw
{
    const GameAutoplayRegistration* GameAutoplay::findActive()
    {
        const RegistrationList<const GameAutoplayRegistration>& registration = GameAutoplayRegistration::getEntries();
        const uint32                                            count        = registration.getCount();
        return count == 0 ? nullptr : registration.getAt( count - 1 );
    }

    bool GameAutoplay::isOn()
    {
        const GameAutoplayRegistration* pActive = findActive();
        return pActive != nullptr && *pActive->_pValue != 0;
    }

    bool GameAutoplay::setOn( bool bOn )
    {
        const GameAutoplayRegistration* pActive = findActive();
        if ( pActive == nullptr )
            return false;
        // 표를 거쳐 써야 변경 콜백이 불리고 전역 변수 패널이 같은 값을 본다(C++ 대입은 콜백을 부르지 않는다).
        GlobalVariableInfo* pInfo = engine::areEngineSubsystemsBound() ? engine::getSubsystem<GlobalVariableManager>().findVariable( pActive->_pVariableName ) : nullptr;
        if ( pInfo != nullptr && pInfo->_pData == pActive->_pValue )
            (void)pInfo->setValue<int32>( bOn ? 1 : 0 ); // 타입이 int32 라 실패하지 않는다
        else
            *pActive->_pValue = bOn ? 1 : 0;
        return true;
    }
} // namespace sw

namespace sw
{
    // 런타임 칸 `IGameAutoplayQuery` 의 등록 — 구현(개발 구성의 `GameAutoplaySubsystem`)이 범위에 인터페이스로 건다. 게임 모듈(게임 모드)도 읽는다.
    SW_ENGINE_SUBSYSTEM_SLOT( IGameAutoplayQuery, GameVisible );
} // namespace sw
