#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/RHIDiagnosticSwitches.h"

#include "Core/CommandLine/CommandLine.h"

#include "Engine/System/Config/EngineDevArguments.h"

namespace sw
{
    expected<bool> RHIDiagnosticSwitches::resolveSwitch( RHIDiagnosticSwitch configValue, string_view argumentSpelling, const CommandLine* pCommandLine, RHIDiagnosticBuild build )
    {
        bool bConfigValue = false;
        switch ( configValue )
        {
            case RHIDiagnosticSwitch::Off:
                bConfigValue = false;
                break;
            case RHIDiagnosticSwitch::On:
                bConfigValue = true;
                break;
            case RHIDiagnosticSwitch::DebugBuildOnly:
                bConfigValue = build == RHIDiagnosticBuild::Debug;
                break;
            case RHIDiagnosticSwitch::NonShippingOnly:
                bConfigValue = build != RHIDiagnosticBuild::Shipping;
                break;
            case RHIDiagnosticSwitch::None:
                return unexpected( Error{ Error::Type::InvalidArgument, "the EngineConfig _rhi diagnostic switch is not set (Off, On, DebugBuildOnly or NonShippingOnly)",
                                          argumentSpelling } );
        }
        // 인자를 적지 않았으면 tryGetArgument 가 false 를 돌려준다(ArgumentList 의 기본값을 쓰지 않는 줄) — 그때만 설정값이다.
        bool bCommandLineValue = false;
        if ( pCommandLine != nullptr && pCommandLine->tryGetArgument( argumentSpelling, bCommandLineValue ) )
            return bCommandLineValue;
        return bConfigValue;
    }

    expected<RHIDiagnosticSwitches> RHIDiagnosticSwitches::resolve( const RHISettings& config, const CommandLine* pCommandLine, RHIDiagnosticBuild build )
    {
        const expected<bool> validation = RHIDiagnosticSwitches::resolveSwitch( config._validationLayer, EngineDevArguments::kRHIValidation._pSpelling, pCommandLine, build );
        const expected<bool> dred       = RHIDiagnosticSwitches::resolveSwitch( config._dred, CommandLine::getArgumentSpelling( CommandLineArgument::RHI_DRED ), pCommandLine, build );
        const expected<bool> breadcrumbs =
            RHIDiagnosticSwitches::resolveSwitch( config._gpuBreadcrumbs, CommandLine::getArgumentSpelling( CommandLineArgument::RHI_BREADCRUMBS ), pCommandLine, build );
        for ( const expected<bool>* pResult : { &validation, &dred, &breadcrumbs } )
        {
            if ( pResult->has_value() == false )
                return unexpected( pResult->error() );
        }
        expected<RHIDiagnosticSwitches> switches{ std::in_place };
        switches->_bValidationLayer = build != RHIDiagnosticBuild::Shipping && *validation;
        switches->_bDRED            = *dred;
        switches->_bGPUBreadcrumbs  = *breadcrumbs;
        return switches;
    }
} // namespace sw
