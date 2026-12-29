#include "pch.h"

#include "Dev/Tools/Client/Automation/Runner/AutomationGoldenUtil.h"

#include "Core/Base/ReadResult.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/Serialization/JSONWriter.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationScenario.h"
#include "Dev/Tools/DevToolsArguments.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Rendering/Graphics/RHI/RHIBackendInfo.h"

#include "sw/config/AutomationReportKeys.gen.h"
#include "sw/config/ScriptReadKeys.gen.h"

namespace sw
{
    namespace
    {
        struct AutomationGoldenUtilInternal
        {
            static constexpr string_view kImageExtension = ".ppm";
            static constexpr string_view kMetaExtension  = ".golden.json";
            static constexpr int32       kMetaIndent     = 4;
        };
    } // namespace

    GoldenResult AutomationGoldenUtil::evaluate( const AutomationImageDifference& difference, const AutomationGoldenLimits& limits, float64 nearLimitRatio )
    {
        const float64 region    = static_cast<float64>( difference._largestDeepRegionPixels );
        const float64 maxRegion = static_cast<float64>( limits._maxDeepRegionPixels );
        const bool    bFail     = difference._differingFraction > limits._maxDifferingFraction || difference._meanDistance > limits._maxMeanDistance || region > maxRegion;
        if ( bFail )
            return GoldenResult::Fail;
        const bool bNear = difference._differingFraction > limits._maxDifferingFraction * nearLimitRatio || difference._meanDistance > limits._maxMeanDistance * nearLimitRatio ||
                           region > maxRegion * nearLimitRatio;
        return bNear ? GoldenResult::PassNearLimit : GoldenResult::Pass;
    }

    GoldenAction AutomationGoldenUtil::decide( ReadResult read, GoldenResult result, test::BaselineWriteMode recording )
    {
        switch ( read )
        {
            case ReadResult::Missing:
                return recording == test::BaselineWriteMode::Off ? GoldenAction::FailMissing : recording == test::BaselineWriteMode::All ? GoldenAction::Write
                                                                                                                                         : GoldenAction::WriteMissing;
            case ReadResult::Invalid:
                return GoldenAction::FailUnreadable; // 있는데 못 읽은 골든은 어느 모드에서도 덮지 않는다
            case ReadResult::Read:
                break;
        }
        const bool bRecordAll = recording == test::BaselineWriteMode::All;
        switch ( result )
        {
            case GoldenResult::Pass:
                return GoldenAction::Keep;
            case GoldenResult::PassNearLimit:
                return bRecordAll ? GoldenAction::Write : GoldenAction::KeepNearLimit;
            case GoldenResult::Fail:
                return bRecordAll ? GoldenAction::Write : GoldenAction::Fail;
            case GoldenResult::SizeChanged:
                return bRecordAll ? GoldenAction::Write : GoldenAction::FailUnreadable;
        }
        return GoldenAction::Fail;
    }

    expected<test::BaselineWriteMode> AutomationGoldenUtil::readWriteMode()
    {
        const CommandLine& commandLine    = engine::EngineScopeUtil::getSubsystem<CommandLine>();
        bool               bUpdate        = false;
        bool               bRecordMissing = false;
        commandLine.overrideIfGiven( DevToolsArguments::kScenarioUpdateGolden, bUpdate );
        commandLine.overrideIfGiven( DevToolsArguments::kScenarioRecordMissingGolden, bRecordMissing );
        if ( bUpdate && bRecordMissing )
            return unexpected( Error{ ErrorType::InvalidArgument, "-scenario-update-golden rewrites every golden and -scenario-record-missing-golden only the missing ones - pick one" } );
        return bUpdate ? test::BaselineWriteMode::All : bRecordMissing ? test::BaselineWriteMode::Missing
                                                                       : test::BaselineWriteMode::Off;
    }

    const utf8* AutomationGoldenUtil::describeWriteReason( ReadResult read, GoldenResult result )
    {
        if ( read == ReadResult::Missing )
            return "missing";
        if ( read != ReadResult::Read || result == GoldenResult::SizeChanged )
            return "size-changed";
        return result == GoldenResult::PassNearLimit ? "near-limit" : "failed";
    }

    optional<string_view> AutomationGoldenUtil::findBackendTag( uint32 backendIndex )
    {
        const utf8* pName = RHIBackendInfoTable::findCommandLineName( static_cast<RHIBackend>( backendIndex ) );
        if ( pName == nullptr )
            return nullopt;
        return string_view{ pName };
    }

    string_view AutomationGoldenUtil::getPlatformTag()
    {
        // 플랫폼마다 골든을 따로 둔다(꼬리 없는 것이 Windows) - 편집기 기본 글꼴이 OS 마다 달라 배치가 다르고, 지금 도는 곳이 소프트웨어 렌더러(lavapipe)다.
#if defined( SW_PLATFORM_LINUX )
        return ".linux";
#elif defined( SW_PLATFORM_WINDOWS )
        return "";
#elif defined( SW_PLATFORM_ANDROID )
        return ".android";
#elif defined( SW_PLATFORM_WEB )
        return ".web";
#else
    #error "Unsupported platform"
#endif
    }

    string AutomationGoldenUtil::makeGoldenFolderID( string_view scenarioSourceID )
    {
        StringBuilder<constant::buffer::kMax1024> id;
        id.appendFormat( "%#/%#/%#", AssetPaths::getDomainName( AssetDomainRole::ScenarioFixture ), kAutomationGoldenFolder, PathUtil::getFolderPart( scenarioSourceID ) );
        return id.toString();
    }

    bool AutomationGoldenUtil::mountFixtureDomain()
    {
        const ProcessRoots& roots = ProcessRoots::get();
        if ( roots._bSourceTree == 0 )
            return false;
        const AbsolutePath folder = roots._project.join( kAutomationFixtureFolder );
        if ( FileUtil::isFolder( folder ) == false )
        {
            SW_LOG_ERROR_ID( "Automation.FixtureFolderMissing", "[Scenario] 시나리오 픽스처 폴더 '%#' 가 없다 - 골든 · 테스트 입력이 그 아래에 있다", folder.c_str() );
            return false;
        }
        return engine::EngineScopeUtil::getSubsystem<AssetPaths>().mountDiskDomain( AssetPaths::getDomainName( AssetDomainRole::ScenarioFixture ), folder ); // 거절하면 이유를 로그로 남긴다
    }

    string AutomationGoldenUtil::makeGoldenID( string_view folderID, string_view scenarioName, string_view goldenName, string_view backendTag, string_view platformTag )
    {
        StringBuilder<constant::buffer::kMax1024> id;
        id.appendFormat( "%#/%#.%#.%#%#%#", folderID, scenarioName, goldenName, backendTag, platformTag, AutomationGoldenUtilInternal::kImageExtension );
        return id.toString();
    }

    string AutomationGoldenUtil::makeMetaID( string_view goldenID )
    {
        using Internal = AutomationGoldenUtilInternal;
        SW_ASSERT( StringUtil::endsWith( goldenID, Internal::kImageExtension ) );
        string id( goldenID.substr( 0, goldenID.size() - Internal::kImageExtension.size() ) );
        id += Internal::kMetaExtension;
        return id;
    }

    string AutomationGoldenUtil::makeMetaText( const AutomationGoldenMeta& meta )
    {
        string     text;
        JSONWriter writer( text, AutomationGoldenUtilInternal::kMetaIndent );
        writer.beginObject();
        writer.key( GoldenMetaKey::kScenario );
        writer.valueString( meta._scenarioID );
        writer.key( "backend" );
        writer.valueString( meta._backendTag );
        writer.key( "platform" );
        writer.valueString( meta._platform );
        writer.key( "commit" );
        writer.valueString( meta._commit );
        writer.key( "recordedUnixMs" );
        writer.valueInt( meta._recordedUnixMs );
        writer.key( "reason" );
        writer.valueString( meta._reason );
        writer.key( "width" );
        writer.valueUint( meta._width );
        writer.key( "height" );
        writer.valueUint( meta._height );
        writer.key( "previousDifference" ); // 쓰기 전 골든과 견준 값 — 없던 · 크기가 다른 골든은 null
        if ( meta._bMeasured )
        {
            writer.beginObject();
            writeDifference( writer, meta._difference );
            writer.endObject();
        }
        else
        {
            writer.valueNull();
        }
        writer.key( "limits" );
        writer.beginObject();
        writeLimits( writer, meta._limits );
        writer.endObject();
        writer.endObject();
        SW_ASSERT( writer.isComplete() );
        text += '\n';
        return text;
    }

    void AutomationGoldenUtil::writeDifference( JSONWriter& writer, const AutomationImageDifference& difference )
    {
        writer.key( AutomationReportKey::kDifferingFraction );
        writer.valueFloat( difference._differingFraction );
        writer.key( AutomationReportKey::kMeanDistance );
        writer.valueFloat( difference._meanDistance );
        writer.key( AutomationReportKey::kLargestDeepRegionPixels );
        writer.valueUint( difference._largestDeepRegionPixels );
    }

    void AutomationGoldenUtil::writeLimits( JSONWriter& writer, const AutomationGoldenLimits& limits )
    {
        writer.key( AutomationReportKey::kMaxDifferingFraction );
        writer.valueFloat( limits._maxDifferingFraction );
        writer.key( AutomationReportKey::kMaxMeanDistance );
        writer.valueFloat( limits._maxMeanDistance );
        writer.key( AutomationReportKey::kMaxDeepRegionPixels );
        writer.valueUint( limits._maxDeepRegionPixels );
    }

    expected<string> AutomationGoldenUtil::findRecordingCommit()
    {
        string                firstLine;
        const expected<int32> exitCode = Process::execute( Process::Command::fromSearchPath( "git", { "-C", string( ProcessRoots::get()._project.str() ), "describe", "--always", "--dirty", "--abbrev=40" } ), {},
                                                           SW_DELEGATE_LAMBDA( Process::OutputDelegate, [&firstLine]( string_view line )
        {
            if ( firstLine.empty() )
                firstLine = string( StringUtil::trim( line ) );
        } ) );
        return readRecordingCommit( exitCode, firstLine );
    }

    expected<string> AutomationGoldenUtil::readRecordingCommit( const expected<int32>& exitCode, string_view firstLine )
    {
        // 기록한 커밋 없이 골든을 쓰지 않는다(폴백 없음) — 메타가 언제 뜬 그림인지 말하지 못하면 다음 리뷰가 그 골든을 믿을 근거가 없다.
        if ( exitCode.has_value() == false )
            return unexpected( Error{ ErrorType::NotFound, "git could not be started (not on PATH) - recording a golden needs git to write the recording commit into its meta", exitCode.error() } );
        if ( *exitCode != 0 )
            return unexpected( Error{ ErrorType::ExternalFailure, "git describe failed (is the project folder a git work tree?) - recording a golden needs the recording commit", firstLine } );
        if ( firstLine.empty() )
            return unexpected( Error{ ErrorType::ExternalFailure, "git describe printed no commit - recording a golden needs the recording commit" } );
        return string( firstLine );
    }
} // namespace sw
