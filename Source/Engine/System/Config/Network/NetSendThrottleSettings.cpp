#include "pch.h"

#include "Engine/System/Config/Network/NetSendThrottleSettings.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/EngineConfig.h"

#include "Foundation/Network/Connection/NetEndpoint.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    void NetSendThrottleSettings::applyTo( NetEndpointDesc& inoutSettings ) const
    {
        inoutSettings._maxBytesPerSecond = _maxBytesPerSecond;
        inoutSettings._sendThrottle      = makeThrottleConfig();
    }

    void NetSendThrottleSettings::applyEngineConfigTo( NetEndpointDesc& inoutSettings )
    {
        engine::EngineScopeUtil::getSubsystem<EngineConfig>()._netSendThrottle.applyTo( inoutSettings );
    }

    void NetSendThrottleSettings::validate( ValidationContext& context ) const
    {
        // 검사 몸통은 Core(NetSendThrottle)에 있어 Engine 의 ValidationContext 를 못 본다. 그 오류 값을 여기서 문맥으로 옮긴다.
        const expected<void> valid = NetSendThrottle::validate( makeThrottleConfig(), _maxBytesPerSecond );
        if ( valid.has_value() == false )
            context.addError( "NetSendThrottleSettings.Invalid", "_netSendThrottle: %#", valid.error() );
    }
} // namespace sw
