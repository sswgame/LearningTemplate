#include "pch.h"

#include "Engine/Serialization/Format/FormatUpgradeStep.h"

#include "Core/Container/string.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"

namespace sw
{
    // 바이트 형식의 판 올림이다. 단계가 `Archive` 를 받으므로 형식(층 0)이 아니라 이 층에서 정의한다(`FormatDesc.h`).
    bool FormatDesc::raise( uint32 fromVersion, vector<uint8>& inoutBody ) const
    {
        if ( fromVersion == _version )
            return true;
        if ( fromVersion > _version || _pSteps == nullptr )
        {
            reportCannotRaise( makeTagText().view(), fromVersion, _version );
            return false;
        }
        for ( uint32 version = fromVersion; version < _version; ++version )
        {
            if ( runStep( _pSteps[version], inoutBody ) == false )
            {
                SW_LOG_ERROR_ID( "FormatUpgrade.StepFailed", "%# format upgrade %# -> %# failed", makeTagText(), version, version + 1 );
                return false;
            }
        }
        return true;
    }

    bool FormatDesc::runStep( FormatStep pStep, vector<uint8>& inoutBody )
    {
        Archive oldBody( inoutBody.data(), inoutBody.size() );
        Archive newBody;
        if ( pStep( oldBody, newBody ) == false || oldBody.isError() || newBody.isError() )
            return false;
        // 단계가 읽지 않은 꼬리(바깥 형식의 칸)는 그대로 옮긴다.
        const uint64 tailSize = oldBody.getRemainingBytes();
        if ( tailSize > 0 )
            newBody.writeBytes( inoutBody.data() + oldBody.getOffset(), tailSize );
        newBody.writeData( inoutBody );
        return true;
    }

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
