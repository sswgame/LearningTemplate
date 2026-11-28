#include "pch.h"

#include "Engine/Serialization/Format/FormatUpgradeStep.h"

#include "Core/Container/string.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/Format/FormatDesc.h"

namespace sw
{
    namespace
    {
        struct FormatUpgradeInternal
        {
            static const FormatUpgradeStep* findStep( FormatUpgradeDomain domain, string_view kind, uint32 fromVersion )
            {
                const RegistrationList<const FormatUpgradeStep>& steps = FormatUpgradeStep::getEntries();
                for ( uint32 index = 0; index < steps.getCount(); ++index )
                {
                    const FormatUpgradeStep* pStep = steps.getAt( index );
                    if ( pStep->_domain == domain && pStep->_fromVersion == fromVersion && string_view{ pStep->_pKind } == kind )
                        return pStep;
                }
                return nullptr;
            }
        };
    } // namespace

    SW_DEFINE_REGISTRATION_LIST( FormatUpgradeStep::getEntries, const FormatUpgradeStep, "FormatUpgradeSteps", RegistrationOrder::Insertion, true )

    string FormatUpgradeStep::getEntryName() const
    {
        const utf8* const                        pDomain = _domain == FormatUpgradeDomain::AssetXML ? "AssetXML:" : "ReflectedType:";
        StringBuilder<constant::buffer::kMax128> name;
        name.appendFormat( "%#%#:%#", pDomain, _pKind != nullptr ? _pKind : "", _fromVersion );
        return string( name.view() );
    }

    bool FormatUpgradeStep::upgrade( FormatUpgradeDomain domain, string_view kind, uint32 fromVersion, uint32 toVersion, FormatUpgradePayload& payload )
    {
        if ( fromVersion > toVersion )
        {
            FormatDesc::reportCannotRaise( kind, fromVersion, toVersion );
            return false;
        }
        for ( uint32 version = fromVersion; version < toVersion; ++version )
        {
            const FormatUpgradeStep* pStep = FormatUpgradeInternal::findStep( domain, kind, version );
            if ( pStep == nullptr )
            {
                FormatDesc::reportCannotRaise( kind, version, toVersion );
                return false;
            }
            if ( pStep->_pFunction( payload ) == false )
            {
                SW_LOG_ERROR_ID( "FormatUpgrade.StepFailed", "%# format upgrade %# -> %# failed", string( kind ).c_str(), version, version + 1 );
                return false;
            }
        }
        return true;
    }

    uint32 FormatUpgradeStep::countSteps( FormatUpgradeDomain domain, string_view kind )
    {
        const RegistrationList<const FormatUpgradeStep>& steps = getEntries();
        uint32                                           count = 0;
        for ( uint32 index = 0; index < steps.getCount(); ++index )
        {
            const FormatUpgradeStep* pStep = steps.getAt( index );
            if ( pStep->_domain == domain && string_view{ pStep->_pKind } == kind )
                ++count;
        }
        return count;
    }
} // namespace sw
