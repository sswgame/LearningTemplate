#include "pch.h"

#include "Engine/Data/Serialization/Format/FormatUpgradeStep.h"

#include "Core/Container/SecretBuffer.h"
#include "Core/Container/string.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    bool FormatUpgradeStep::runStep( FormatDescUpgradeFunction pStep, vector<uint8>& inoutBytes, size_t headBytes )
    {
        // 본문은 저장소 레코드(비밀 칸)일 수 있어 새 본문을 비밀 아카이브에 쓴다. 단계는 드물게 돌아 지우는 비용은 작다.
        Archive oldBody( inoutBytes.data() + headBytes, inoutBytes.size() - headBytes );
        Archive newBody = Archive::makeSecret();
        newBody.writeBytes( inoutBytes.data(), headBytes ); // 머리는 그대로 앞에 둔다 — 본문을 따로 떼었다 다시 붙이지 않는다
        const bool bStepFailed = pStep( oldBody, newBody ) == false || oldBody.isError();
        if ( bStepFailed || newBody.isError() )
            return false;
        // 단계가 읽지 않은 꼬리(바깥 형식의 칸)는 그대로 옮긴다.
        const uint64 tailSize = oldBody.getRemainingBytes();
        if ( tailSize > 0 )
            newBody.writeBytes( inoutBytes.data() + headBytes + oldBody.getOffset(), tailSize );
        // `writeData` 는 비운 뒤 덧붙여 옛 본문을 용량에 남기거나 늘리며 놓는다. 먼저 지우고 새 크기를 잡는다.
        Memory::secureZero( inoutBytes.data(), inoutBytes.size() );
        inoutBytes.clear();
        SecretBuffer::grow( inoutBytes, static_cast<size_t>( newBody.getSize() ) );
        newBody.writeData( inoutBytes );
        return true;
    }

    namespace
    {
        struct FormatUpgradeStepInternal
        {
            /** @brief 단계 하나를 돈 결과입니다. 빠진 단계와 실패한 단계는 다른 로그를 남긴다. */
            ENUM()
            enum class StepResult : uint8
            {
                Missing,
                Failed,
                Done,
            };

            /**
             * @brief @p type 의 판 @p fromVersion 을 @p toVersion 까지 한 판씩 올리는 사슬 하나입니다. 바이트 형식 단계(`upgrade`)와 등록 단계(`upgrade`)가 함께 쓴다.
             * @p fnRunStep( version ) 은 그 판의 단계를 돌린다.
             */
            template <typename FnRunStep>
            static bool runChain( string_view type, uint32 fromVersion, uint32 toVersion, FnRunStep&& fnRunStep )
            {
                if ( fromVersion > toVersion )
                {
                    FormatDesc::reportCannotUpgrade( type, fromVersion, toVersion );
                    return false;
                }
                for ( uint32 version = fromVersion; version < toVersion; ++version )
                {
                    const StepResult result = fnRunStep( version );
                    if ( result == StepResult::Missing )
                    {
                        FormatDesc::reportCannotUpgrade( type, version, toVersion );
                        return false;
                    }
                    if ( result == StepResult::Failed )
                    {
                        SW_LOG_ERROR_ID( "FormatUpgrade.StepFailed", "%# format upgrade %# -> %# failed", type, version, version + 1 );
                        return false;
                    }
                }
                return true;
            }

            /** @brief 바이트 형식의 단계 사슬입니다. @p inoutBytes 앞 @p headBytes 는 단계에 보이지 않고 그대로 남습니다. */
            static bool runFormatChain( const StateFormatDesc& format, uint32 fromVersion, vector<uint8>& inoutBytes, size_t headBytes )
            {
                const fixed_string<constant::buffer::kMax16> tag = format.makeTagText();
                return runChain( tag.view(), fromVersion, format._version, [&]( uint32 version ) -> StepResult
                { return FormatUpgradeStep::runStep( format._pSteps[version], inoutBytes, headBytes ) ? StepResult::Done : StepResult::Failed; } ); // 판이 단계 수라 `version` 의 단계는 늘 있다
            }

            static const FormatUpgradeStep* findStep( FormatUpgradeDomain domain, string_view type, uint32 fromVersion )
            {
                const RegistrationList<const FormatUpgradeStep>& steps = FormatUpgradeStep::getEntries();
                for ( uint32 index = 0; index < steps.getCount(); ++index )
                {
                    const FormatUpgradeStep* pStep       = steps.getAt( index );
                    const bool               bSameSource = pStep->_domain == domain && pStep->_fromVersion == fromVersion;
                    if ( bSameSource && string_view{ pStep->_pType } == type )
                        return pStep;
                }
                return nullptr;
            }
        };
    } // namespace

    bool FormatUpgradeStep::upgrade( const StateFormatDesc& format, uint32 fromVersion, vector<uint8>& inoutBody )
    {
        return FormatUpgradeStepInternal::runFormatChain( format, fromVersion, inoutBody, 0 );
    }

    bool FormatUpgradeStep::upgradeWithHead( const StateFormatDesc& format, uint32 fromVersion, vector<uint8>& inoutBytes )
    {
        if ( FormatUpgradeStepInternal::runFormatChain( format, fromVersion, inoutBytes, FormatDesc::kHeadBytes ) == false )
            return false;
        ByteWriter{ inoutBytes }.writePodAt( sizeof( uint32 ), format._version ); // 머리의 판 칸(표 다음)
        return true;
    }

    SW_DEFINE_REGISTRY( FormatUpgradeStep::getEntries, RegistrationList<const FormatUpgradeStep>, RegistrationOrder::Insertion )

    string FormatUpgradeStep::getEntryName() const
    {
        // 이름은 등록할 때 짓는다. 등록 줄은 정적 초기화에서 오르고(`SW_STATIC_REGISTRATION`) 그때는 타입 표가 묶이기 전이라 `EnumNameCache::getEnumName` 이 답하지 못한다 — 자리 글을 여기서 붙인다.
        StringBuilder<constant::buffer::kMax128> name;
        switch ( _domain ) // default 를 두지 않는다 - 자리를 더하면 컴파일러가 여기를 알린다(이름이 겹치면 중복 검사가 다른 자리의 단계를 거절한다)
        {
            case FormatUpgradeDomain::AssetXML:
                name.append( "AssetXML" );
                break;
            case FormatUpgradeDomain::ReflectedType:
                name.append( "ReflectedType" );
                break;
        }
        name.appendFormat( ":%#:%#", _pType != nullptr ? _pType : "", _fromVersion );
        return name.toString();
    }

    bool FormatUpgradeStep::upgrade( string_view type, uint32 fromVersion, uint32 toVersion, Payload& payload )
    {
        using StepResult                 = FormatUpgradeStepInternal::StepResult;
        const FormatUpgradeDomain domain = payload.getDomain();
        return FormatUpgradeStepInternal::runChain( type, fromVersion, toVersion, [&]( uint32 version ) -> StepResult
        {
            const FormatUpgradeStep* pStep = FormatUpgradeStepInternal::findStep( domain, type, version );
            if ( pStep == nullptr )
                return StepResult::Missing;
            return pStep->_pFunction( payload ) ? StepResult::Done : StepResult::Failed;
        } );
    }
} // namespace sw

#include "FormatUpgradeStep.cpp.gen.inl"
