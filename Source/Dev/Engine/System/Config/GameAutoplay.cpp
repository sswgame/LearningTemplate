#include "pch.h"

#include "Dev/Engine/System/Config/GameAutoplay.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

namespace sw
{
    SW_DEFINE_REGISTRATION_LIST( GameAutoplayRegistration::getEntries, const GameAutoplayRegistration, "GameAutoplayRegistry", RegistrationOrder::Insertion )

    bool GameAutoplayRegistration::isEnabled() const
    {
        return static_cast<int32>( *_pValue ) != 0;
    }

    void GameAutoplayRegistration::setEnabled( bool bOn ) const
    {
        // 표를 거쳐 써야 변경 콜백이 불리고 전역 변수 패널이 같은 값을 본다(C++ 대입은 콜백을 부르지 않는다).
        GlobalVariableInfo* pInfo = engine::EngineScopeUtil::getSubsystem<GlobalVariableManager>().findVariable( _pVariableName );
        if ( pInfo != nullptr && pInfo->_pData == GlobalVariableUtil::getData( *_pValue ) )
            (void)pInfo->setValue<int32>( bOn ? 1 : 0 ); // 타입이 int32 라 실패하지 않는다
        else
            *_pValue = bOn ? 1 : 0;
    }
} // namespace sw
