#include "pch.h"

#include "Engine/Serialization/Format/FormatUpgradeStep.h"

#include "Core/Container/SecretBuffer.h"
#include "Core/Container/string.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Serialization/Serializer/Archive.h"

namespace sw
{
    bool FormatUpgradeStep::raise( const FormatDesc& format, uint32 fromVersion, vector<uint8>& inoutBody )
    {
        if ( fromVersion == format._version )
            return true;
        if ( fromVersion > format._version || format._pSteps == nullptr )
        {
            FormatDesc::reportCannotRaise( format.makeTagText().view(), fromVersion, format._version );
            return false;
        }
        for ( uint32 version = fromVersion; version < format._version; ++version )
        {
            if ( runStep( format._pSteps[version], inoutBody ) == false )
            {
                SW_LOG_ERROR_ID( "FormatUpgrade.StepFailed", "%# format upgrade %# -> %# failed", format.makeTagText(), version, version + 1 );
                return false;
            }
        }
        return true;
    }

    bool FormatUpgradeStep::runStep( FormatStep pStep, vector<uint8>& inoutBody )
    {
        // 본문은 저장소 레코드(비밀 칸)일 수 있어 새 본문을 비밀 아카이브에 쓴다. 단계는 드물게 돌아 지우는 비용은 작다.
        Archive    oldBody( inoutBody.data(), inoutBody.size() );
        Archive    newBody     = Archive::makeSecret();
        const bool bStepFailed = pStep( oldBody, newBody ) == false || oldBody.isError();
        if ( bStepFailed || newBody.isError() )
            return false;
        // 단계가 읽지 않은 꼬리(바깥 형식의 칸)는 그대로 옮긴다.
        const uint64 tailSize = oldBody.getRemainingBytes();
        if ( tailSize > 0 )
            newBody.writeBytes( inoutBody.data() + oldBody.getOffset(), tailSize );
        // `writeData` 는 비운 뒤 덧붙여 옛 본문을 용량에 남기거나 늘리며 놓는다. 먼저 지우고 새 크기를 잡는다.
        Memory::secureZero( inoutBody.data(), inoutBody.size() );
        inoutBody.clear();
        SecretBuffer::grow( inoutBody, static_cast<size_t>( newBody.getSize() ) );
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
                    const FormatUpgradeStep* pStep       = steps.getAt( index );
                    const bool               bSameSource = pStep->_domain == domain && pStep->_fromVersion == fromVersion;
                    if ( bSameSource && string_view{ pStep->_pKind } == kind )
                        return pStep;
                }
                return nullptr;
            }
        };
    } // namespace

    SW_DEFINE_REGISTRATION_LIST( FormatUpgradeStep::getEntries, const FormatUpgradeStep, "FormatUpgradeSteps", RegistrationOrder::Insertion, true )

    string FormatUpgradeStep::getEntryName() const
    {
        const utf8* pDomain = "";
        switch ( _domain ) // default 를 두지 않는다 - 자리를 더하면 컴파일러가 여기를 알린다(이름이 겹치면 중복 검사가 다른 자리의 단계를 거절한다)
        {
            case FormatUpgradeDomain::AssetXML:
                pDomain = "AssetXML";
                break;
            case FormatUpgradeDomain::ReflectedType:
                pDomain = "ReflectedType";
                break;
        }
        StringBuilder<constant::buffer::kMax128> name;
        name.appendFormat( "%#:%#:%#", pDomain, _pKind != nullptr ? _pKind : "", _fromVersion );
        return string( name.view() );
    }

    bool FormatUpgradeStep::upgrade( string_view kind, uint32 fromVersion, uint32 toVersion, FormatUpgradePayload& payload )
    {
        const FormatUpgradeDomain domain = payload.getDomain();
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
