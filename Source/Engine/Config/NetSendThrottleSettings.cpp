#include "pch.h"

#include "Engine/Config/NetSendThrottleSettings.h"

#include "Core/Log/Logger.h"

#include "Engine/Config/ConfigSubsystem.h"
#include "Engine/Config/EngineConfig.h"

#include "sw/config/ConfigConstants.h"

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

    bool NetSendThrottleSettings::loadFromEngineConfigFile( NetEndpointDesc& inoutSettings )
    {
        EngineConfig     engineConfig;
        const ReadResult read = ConfigSubsystem::readConfigFile( engineConfig, ConfigSubsystem::resolveConfigPath( config::kFileRuntimeEngineConfig ) );
        if ( read == ReadResult::Missing )
            SW_LOG_ERROR_ID( "NetSendThrottleSettings.EngineConfigMissing", "%# is missing - the net endpoint stays closed", config::kFileRuntimeEngineConfig );
        if ( read != ReadResult::Read )
            return false; // 틀린 칸은 읽기가 이름과 함께 남겼다
        engineConfig._netSendThrottle.applyTo( inoutSettings );
        return true;
    }

    void NetSendThrottleSettings::validate( ValidationContext& context ) const
    {
        // 검사 몸통은 Core(NetSendThrottle)에 있어 Engine 의 ValidationContext 를 못 본다. 그 오류 값을 여기서 문맥으로 옮긴다.
        const expected<void> valid = NetSendThrottle::validate( makeThrottleConfig(), _maxBytesPerSecond );
        if ( valid.has_value() == false )
            context.addError( "NetSendThrottleSettings.Invalid", "_netSendThrottle: %# (%#)", valid.error().message(), valid.error().detail() );
    }
} // namespace sw
