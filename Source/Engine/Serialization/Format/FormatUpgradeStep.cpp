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
            /** @brief 단계 하나를 돈 결과입니다. 빠진 단계와 실패한 단계는 다른 로그를 남긴다. */
            enum class StepResult : uint8
            {
                Missing,
                Failed,
                Done
            };

            /**
             * @brief @p kind 의 판 @p fromVersion 을 @p toVersion 까지 한 판씩 올리는 사슬 하나입니다. 바이트 형식 단계(`raise`)와 등록 단계(`upgrade`)가 함께 쓴다.
             * @p fnRunStep( version ) 은 그 판의 단계를 돌린다.
             */
            template <typename FnRunStep>
            static bool runChain( string_view kind, uint32 fromVersion, uint32 toVersion, FnRunStep&& fnRunStep )
            {
                if ( fromVersion > toVersion )
                {
                    FormatDesc::reportCannotRaise( kind, fromVersion, toVersion );
                    return false;
                }
                for ( uint32 version = fromVersion; version < toVersion; ++version )
                {
                    const StepResult result = fnRunStep( version );
                    if ( result == StepResult::Missing )
                    {
                        FormatDesc::reportCannotRaise( kind, version, toVersion );
                        return false;
                    }
                    if ( result == StepResult::Failed )
                    {
                        SW_LOG_ERROR_ID( "FormatUpgrade.StepFailed", "%# format upgrade %# -> %# failed", kind, version, version + 1 );
                        return false;
                    }
                }
                return true;
            }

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

    bool FormatUpgradeStep::raise( const FormatDesc& format, uint32 fromVersion, vector<uint8>& inoutBody )
    {
        using StepResult                                 = FormatUpgradeInternal::StepResult;
        const fixed_string<constant::buffer::kMax16> tag = format.makeTagText();
        return FormatUpgradeInternal::runChain( tag.view(), fromVersion, format._version, [&]( uint32 version ) -> StepResult
        {
            if ( format._pSteps == nullptr )
                return StepResult::Missing;
            return runStep( format._pSteps[version], inoutBody ) ? StepResult::Done : StepResult::Failed;
        } );
    }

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
        using StepResult                 = FormatUpgradeInternal::StepResult;
        const FormatUpgradeDomain domain = payload.getDomain();
        return FormatUpgradeInternal::runChain( kind, fromVersion, toVersion, [&]( uint32 version ) -> StepResult
        {
            const FormatUpgradeStep* pStep = FormatUpgradeInternal::findStep( domain, kind, version );
            if ( pStep == nullptr )
                return StepResult::Missing;
            return pStep->_pFunction( payload ) ? StepResult::Done : StepResult::Failed;
        } );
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
