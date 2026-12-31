#include "pch.h"

#include "Dev/Tools/Automation/Interface/AutomationScenario.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Asset/AssetReferenceFields.h"
#include "Dev/Tools/Automation/AutomationRunnerParams.h"
#include "Dev/Tools/Automation/AutomationScaleText.h"
#include "Dev/Tools/Automation/Interface/AutomationResult.h"
#include "Dev/Tools/Automation/Interface/AutomationStepParams.h"
#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"
#include "Dev/Tools/Automation/Interface/AutomationTimeLimits.h"
#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/Pack/PackManager.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /**
     * @struct AutomationStepAttributes
     * @brief 단계 원소의 속성 전부입니다. 단계 종류가 원소 이름이라 속성 이름은 단계마다 다르다 — 열린 이름 목록으로 받아 두고 단계 처리기가 제 구조체로 읽는다(`AutomationStep::readProperties`).
     */
    REFLECT()
    struct AutomationStepAttributes
    {
        REFLECT_BODY();

        PROPERTY()
        ExtraAttributeList<NamedText> _listAttribute{};
    };

    /**
     * @struct AutomationScenarioRoot
     * @brief `<Scenario>` 루트 속성의 스키마입니다 — 받는 속성 · 범위는 `PROPERTY` 가 정한다(`AutomationLoad` · 단계 인자와 같은 읽기).
     * @details 적었는지가 뜻을 가르거나 기본값이 `AutomationScenario` 에 있는 칸은 optional 이다(기본값을 이 구조체에 또 적지 않는다). 칸 사이 · 상수와의 비교는 읽는 쪽이 본다.
     */
    REFLECT()
    struct AutomationScenarioRoot
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Scenario name; names the report and the output folder (required)" )
        string _name{};
        PROPERTY( Min = 0, Units = s, Tooltip = "Fixed simulation step in seconds, more than zero; declaring it enables <AdvanceSimulation>" )
        optional<float32> _fixedDelta{};
        PROPERTY( Min = 0, Max = 2147483647, Tooltip = "Frame limit of the written frames" )
        optional<uint32> _timeoutFrames{};
        PROPERTY( Min = 0, Max = 2147483647, Tooltip = "Frames to wait for the start condition" )
        optional<uint32> _startTimeoutFrames{};
        PROPERTY( Units = s, Tooltip = "Wall clock limit from start to end, more than zero and below the clock-hold timeout" )
        optional<Duration> _wallTimeout{};
        PROPERTY( Name = "input", Tooltip = "exclusive (default) or mixed" )
        string _inputMode{};
        PROPERTY( Name = "startAfter" )
        optional<AutomationStartCondition> _startCondition{};
        PROPERTY( Name = "requireForeground", Tooltip = "Needs the window in the foreground; needs input=\"mixed\"" )
        optional<bool> _bRequiresForeground{};
        PROPERTY( Name = "editor", Tooltip = "Runs with the editor enabled" )
        optional<bool> _bRequiresEditor{};
        PROPERTY( Name = "present", Tooltip = "Presents the drawn frames on screen even when unattended" )
        optional<bool> _bPresents{};
        PROPERTY( Name = "presentCapture", Tooltip = "Keeps the Present capture on during the scenario (default true)" )
        optional<bool> _bKeepsPresentCapture{};
        PROPERTY( Name = "compilesShaders", Tooltip = "The scenario edits shaders or materials and compiles them; without it a shader that is not baked is an error" )
        optional<bool> _bAllowsShaderCompile{};
        PROPERTY( Name = "needsModule", Tooltip = "Modules that must all be enabled, comma separated" )
        optional<string> _requiredModules{}; ///< 적었는지가 뜻이다(적고 비우면 오류)
        PROPERTY( Tooltip = "Sequential ctest chain (Scenario.<pack>.<chain>) that runs this scenario one backend at a time instead of the game chain" )
        string _chain{}; ///< 구성(Test/Integration/Scenario/CMakeLists.txt)만 읽고 실행기는 읽지 않는다
    };

    /** @brief `<Scratch from as>` 의 인자입니다 — 원본 폴더(추적 중인 픽스처)와 사본 폴더(`scratch/…`). */
    REFLECT()
    struct AutomationScratchParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        DataPath _from; ///< 폴더(정체성이 없다)나 사본 원본 하나
        PROPERTY( Required )
        string _as{}; ///< 만들 사본 자리(`scratch/…`) — 아직 없는 자리라 글이다
    };

    /** @brief `<AdvanceSimulation frames [render]>` 의 인자입니다. 고정 프레임 시간이 있는지는 읽는 쪽(`AutomationScenario`)이 본다. */
    REFLECT()
    struct AutomationAdvanceSimulationParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 1, Tooltip = "Simulation frames to advance" )
        uint32 _frames{ 1 };
        PROPERTY( Name = "render", Tooltip = "true draws every frame; by default only the last few frames are drawn" )
        bool _bRender{ false };
    };

    /** @brief `<AllowLog id reason>` 의 인자입니다. 빈 글 · 와일드카드는 읽는 쪽이 거절한다. */
    REFLECT()
    struct AutomationAllowLogParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Tooltip = "Log id this scenario may emit" )
        string _id{};
        PROPERTY( Required, Tooltip = "Why the log is allowed here" )
        string _reason{};
    };

    /** @brief `<Launch variable value>` 의 인자입니다. `gv_` 앞머리 · 공백 없는 값 · 중복은 읽는 쪽이 본다. */
    REFLECT()
    struct AutomationLaunchParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _variable{};
        PROPERTY( Required )
        string _value{};
    };

    namespace
    {
        struct AutomationScenarioInternal
        {
            static constexpr uint32 kDefaultTimeoutFrames      = 3600;
            static constexpr uint32 kDefaultStartTimeoutFrames = 1200;

            /**
             * @brief 파일을 찾지 못한 이유를 막힌 단계(`[read]`)와 함께 적습니다. 에셋 ID 가 안 풀리는 원인(콘텐츠 루트 · 작업 폴더 · 낱개 파일 금지 구성)이 로그 한 줄에 보이게 한다.
             */
            [[nodiscard]] static string describeReadFailure( string_view path )
            {
                const optional<DiskPath>                 looseFile = engine::EngineScopeUtil::getSubsystem<AssetPaths>().findLooseFile( path );
                const string                             loosePath = looseFile.has_value() ? looseFile->str() : string{};
                const bool                               bPackOnly = engine::EngineScopeUtil::getSubsystem<AssetManager>().getContentMount().getPackManager().getContentSource() != ContentSource::Source;
                StringBuilder<constant::buffer::kMax512> reason;
                reason.appendFormat( "[read] not found (content root '%#', working folder '%#', ", engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath().str(), FileUtil::getCurrentPath().str() );
                if ( loosePath.empty() )
                    reason.append( "loose file unresolved" );
                else
                    reason.appendFormat( "loose file '%#' is not a file", loosePath );
                reason.append( bPackOnly ? ", this build reads packs only and the id is in none of them)" : ", the id is in none of the mounted packs)" );
                return reason.toString();
            }

            /** @brief 속성 값이 틀렸다는 오류입니다. 대상은 `이름='값'` 입니다. */
            [[nodiscard]] static Error makeValueError( const utf8* pMessage, string_view name, string_view value )
            {
                return Error{ Error::Type::InvalidArgument, pMessage, name }.appendDetail( "='" ).appendDetail( value ).appendDetail( "'" );
            }

            /** @brief 칸 읽기(`XMLFields`)가 진 오류입니다. 뒤 문제는 대개 첫 문제의 결과라 첫 글만 싣는다(글이 원소 이름을 담는다). */
            [[nodiscard]] static Error makeFieldReadError( const utf8* pMessage, const ValidationContext& issues )
            {
                Error error{ Error::Type::InvalidArgument, pMessage };
                if ( issues.getIssues().empty() == false )
                    error.appendDetail( "attributes: " ).appendDetail( issues.getIssues().front()._message );
                return error;
            }

            /** @brief 선언 원소 하나를 스키마 구조체 @p TParams 로 읽습니다. 모르는 이름 · 필수 · 범위는 `PROPERTY` 가 정한다(단계 인자 읽기와 같은 규칙, @p pfnOtherChild 는 `XMLFields::readProperties` 와 같다). */
            template <typename TParams>
            [[nodiscard]] static expected<TParams> readElement( const XMLNode& node, XMLFields::AcceptAttributeFunction pfnOtherChild = nullptr )
            {
                ValidationContext           issues;
                PropertyReadResult<TParams> read = XMLFields::readProperties<TParams>( node, issues, nullptr, pfnOtherChild );
                if ( read._bValid == false )
                    return unexpected( makeFieldReadError( "attributes do not fit the element", issues ) );
                return std::move( read._value );
            }

            /**
             * @brief 프레임 자리 @p cursor 를 @p frames 만큼 옮긴 자리입니다. `MathUtil::kMaxInt32` 를 넘으면 오류입니다.
             * @details 단계 프레임은 uint32 라 맨 덧셈은 말없이 감겨 뒤 단계가 앞 프레임에 선다. 상한을 int32 끝으로 두어 `+ 1` 도 감기지 않는다.
             */
            [[nodiscard]] static expected<uint32> advanceCursor( uint32 cursor, uint64 frames )
            {
                const uint64 next = static_cast<uint64>( cursor ) + frames;
                if ( next > static_cast<uint64>( MathUtil::kMaxInt32 ) )
                    return unexpected( Error{ Error::Type::InvalidArgument, "the scenario runs past the last frame index (the <AdvanceSimulation frames> and hold lengths add up too far)" } );
                return static_cast<uint32>( next );
            }

            /**
             * @brief `<AdvanceSimulation frames="N" [render="true"]/>` 를 읽습니다. 시뮬레이션을 고정 프레임 N 개 진행합니다 — 시간 자체가 테스트 내용인 구간(누른 채인 구간 · 이동 거리 ·
             *        "다음 프레임에" 단언 · 프레임 경계 맞추기 · 사진 앞 진행 · "아무 일도 안 일어난다" 를 본 뒤의 `<Expect>`)에만 쓴다. 무엇이 끝나기를 기다리는 것은 `<WaitUntil>`(시한은 넘으면 실패)이다.
             * @details 고정 프레임 시간을 적은 시나리오(루트 `fixedDelta`)만 받는다 — N 프레임이 몇 초인지 파일에서 읽혀야 한다.
             *          기본은 그리지 않고 진행한다. 바로 뒤 단계가 그린 결과를 읽을 때만(`AutomationScenario::needsDrawnAdvanceTail`) 마지막 몇 프레임을 그린다(수는 `Config/Dev/DevConfig.json:_goldenImage` 의 `_advanceDrawnFrames`).
             *          `render="true"` 는 모든 프레임을 그린다(재지 않는 부하 실행만 앞 `_advanceDrawnFrames` 호스트 프레임) — 그린 프레임 자체가 내용인 구간(프레임 시간 측정 · 부하 측정 창 · 그리지 않는 진행과 견줄 기준 · 에디터 UI 가 그려야 도는 입력).
             *          `<Load>` 가 없는 시나리오에서 뒤에 그린 결과를 읽는 단계(`mayReadDrawnResult`)가 없으면 읽기 오류다 — 그리기만 늘린다.
             *          언리얼 기능 테스트의 `FWaitForFrames` 잠복 명령 · 유니티 테스트의 `yield return new WaitForFixedUpdate()` 반복 · Godot GUT 의 `simulate( obj, N, delta )` 와 같은 자리다.
             *          예전의 `<Wait frames>` 는 그리며 흘리는 진행이었다 — 이제 `render="true"` 가 그 자리다(`render=false` 결정을 기본값으로 뒤집었다).
             */
            [[nodiscard]] static expected<AutomationAdvanceSimulationParams> readAdvanceSimulation( const XMLNode& node, bool bFixedDeltaDeclared )
            {
                if ( bFixedDeltaDeclared == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "<AdvanceSimulation> needs a fixed frame time - set fixedDelta on <Scenario>" } );
                return readElement<AutomationAdvanceSimulationParams>( node );
            }

            /**
             * @brief @p step 이 그린 결과(`AutomationWatchRegistration::needsDrawnFrame` 인 단계 · 감시 값 — `Render` · `DrawnFrame`)를 읽을 수 있으면 true 입니다.
             * @details 이 프로세스에 등록되지 않은 이름(없는 모듈의 단계 · 감시 값)은 읽는다고 본다 — 그리기를 빼거나 시나리오를 거절하는 쪽이 틀리지 않게.
             */
            [[nodiscard]] static bool mayReadDrawnResult( const AutomationStep& step )
            {
                const AutomationStepRegistration*  pRegistration = AutomationStepRegistry::find( step._type );
                const bool                         bNamesWatch   = step.readPart<AutomationRecordParams>().has_value();
                const AutomationWatchRegistration* pWatch        = AutomationWatchRegistry::findRegistrationForStep( step );
                const bool                         bUnknown      = pRegistration == nullptr || ( bNamesWatch && pWatch == nullptr );
                if ( bUnknown )
                    return true;
                return AutomationWatchRegistration::needsDrawnFrame( pRegistration->_source ) || ( pWatch != nullptr && AutomationWatchRegistration::needsDrawnFrame( pWatch->_source ) );
            }

            /**
             * @brief `<Launch variable="gv_…" value="…"/>` 하나를 읽어 @p inoutList 에 더합니다.
             * @details 값은 명령줄 토큰 하나가 되므로 공백 · 따옴표를 받지 않는다. 같은 변수를 두 번 적으면 어느 쪽이 이기는지 모호하므로 오류다.
             */
            [[nodiscard]] static expected<void> readLaunchVariable( const XMLNode& node, vector<NamedText>& inoutList )
            {
                const expected<AutomationLaunchParams> read = readElement<AutomationLaunchParams>( node );
                if ( read.has_value() == false )
                    return unexpected( read.error() );
                NamedText  entry{ read->_variable, read->_value };
                const bool bWellFormed = StringUtil::startsWith( entry._name, "gv_" ) && entry._value.empty() == false && entry._value.find_first_of( " 	\"'" ) == string::npos;
                if ( bWellFormed == false )
                    return unexpected( makeValueError( "<Launch> needs variable=\"gv_…\" and a value without spaces or quotes", entry._name, entry._value ) );
                for ( const NamedText& declared : inoutList )
                {
                    if ( declared._name == entry._name )
                        return unexpected( Error{ Error::Type::AlreadyExists, "<Launch> declares the variable twice", entry._name } );
                }
                inoutList.push_back( std::move( entry ) );
                return {};
            }
        };
    } // namespace

    AbsolutePath AutomationScenario::makeOutputFolderPath()
    {
        return ProcessRoots::get()._output.join( config::kDirAutomation ); // `kAutomationOutputFolder` 의 디스크 자리 - 작업 폴더가 아니라 실행 산출물 루트다
    }

    AutomationRunResult::AutomationRunResult( AutomationResult result, AutomationFailureType type, string_view reason, string_view stepLocation, bool bSkippedByBuild )
        : _result{ result }
        , _type{ type }
        , _bSkippedByBuild{ static_cast<uint8>( bSkippedByBuild ? 1 : 0 ) }
        , _reserved{ 0 }
        , _reason{ reason }
        , _stepLocation{ stepLocation }
        , _repeatKey{}
    {
    }

    AutomationRunResult AutomationRunResult::passed()
    {
        return AutomationRunResult{ AutomationResult::Passed, AutomationFailureType::Assertion, {}, {}, false };
    }

    AutomationRunResult AutomationRunResult::skipped( string_view reason, bool bByBuild )
    {
        return AutomationRunResult{ AutomationResult::Skipped, AutomationFailureType::Assertion, reason, {}, bByBuild };
    }

    AutomationRunResult AutomationRunResult::failed( AutomationFailureType type, string_view reason, string_view stepLocation )
    {
        return AutomationRunResult{ getResultOf( type ), type, reason, stepLocation, false };
    }

    AutomationRunResult AutomationRunResult::concludeWithFailures( string_view firstFailure, AutomationFailureType firstType ) const
    {
        if ( _result != AutomationResult::Passed || firstFailure.empty() )
            return *this;
        return failed( firstType, firstFailure, {} );
    }

    AutomationRunResult AutomationRunResult::concludeWithUnhandledLogs( const vector<string>& listUnhandled ) const
    {
        if ( _result != AutomationResult::Passed || listUnhandled.empty() )
            return *this;
        StringBuilder<constant::buffer::kMax256> reason;
        reason.append( listUnhandled.front() );
        if ( listUnhandled.size() > 1 )
            reason.appendFormat( " (+%#)", listUnhandled.size() - 1 );
        return failed( AutomationFailureType::UnhandledLog, reason.view(), {} );
    }

    AutomationRunResult AutomationRunResult::withRepeatKey( string_view key ) const
    {
        AutomationRunResult copy = *this;
        copy._repeatKey          = string( key );
        return copy;
    }

    string AutomationRunResult::describe() const
    {
        string text;
        if ( isFailure() )
        {
            StringBuilder<constant::buffer::kMax256> failureText;
            failureText.appendFormat( "%# - %#", EnumNameCache::getEnumName( _type ), _reason );
            text = failureText.toString();
        }
        else
        {
            text = _reason;
        }
        for ( utf8& character : text )
        {
            if ( character == '\n' || character == '\r' )
                character = ' ';
        }
        return text;
    }

    AutomationResult AutomationRunResult::getResultOf( AutomationFailureType type )
    {
        switch ( type )
        {
            case AutomationFailureType::LoadError:
                return AutomationResult::LoadError;
            case AutomationFailureType::UnhandledLog:
                return AutomationResult::UnhandledLog;
            case AutomationFailureType::WaitTimeout:
            case AutomationFailureType::WaitStalled:
            case AutomationFailureType::Hang:
                return AutomationResult::TimedOut;
            default:
                return AutomationResult::Failed; // 제 결과 갈래가 없는 까닭은 모두 판정 실패다
        }
    }

    string AutomationScenario::getScenarioStem( string_view path )
    {
        const string_view fileName = PathUtil::getFileNamePart( path );
        return string( fileName.substr( 0, fileName.find( '.' ) ) );
    }

    void AutomationScratchFolder::validate( ValidationContext& context ) const
    {
        // 사본 도메인 이름은 표(`ContentFolders.json` `_domainRoles`)가 정한다. 시나리오가 적은 앞머리가 표와 다르면 다른 폴더를 쓰지 않고 여기서 거절한다.
        const string_view scratchDomain = AssetPaths::getDomainName( AssetDomainRole::Scratch );
        if ( _sourceID.empty() || _scratchID.empty() )
        {
            context.addError( "AutomationScratch.Invalid", "<Scratch> needs from=\"<asset id>\" and as=\"%#/<name>\"", scratchDomain );
            return;
        }
        const bool bLeavesTree = PathUtil::hasParentComponent( _sourceID ) || PathUtil::hasParentComponent( _scratchID );
        if ( bLeavesTree )
        {
            context.addError( "AutomationScratch.Invalid", "<Scratch> ids may not use '..'" );
            return;
        }
        if ( AssetPaths::isUnderDomain( _scratchID, scratchDomain ) == false )
        {
            context.addError( "AutomationScratch.Invalid", "<Scratch as> must sit under %#/ - the scratch domain named by ContentFolders.json _domainRoles (%#)", scratchDomain, _scratchID );
            return;
        }
        if ( AssetPaths::isScratchAssetID( _sourceID ) )
            context.addError( "AutomationScratch.Invalid", "<Scratch from> must be a tracked folder, not another scratch copy (%#)", _sourceID );
    }

    string AutomationScratch::rebaseText( string_view text, string_view fromID, string_view toID )
    {
        string result;
        result.reserve( text.size() );
        size_t cursor = 0;
        while ( cursor < text.size() )
        {
            const size_t hit = text.find( fromID, cursor );
            if ( hit == string_view::npos || fromID.empty() )
                break;
            const size_t end            = hit + fromID.size();
            const bool   bStartBoundary = hit == 0 || AssetReferenceFields::isAssetIDChar( text[hit - 1] ) == false;
            const bool   bEndBoundary   = end == text.size() || text[end] == '/' || AssetReferenceFields::isAssetIDChar( text[end] ) == false;
            const bool   bAtBoundary    = bStartBoundary && bEndBoundary;
            result.append( text.substr( cursor, hit - cursor ) );
            result.append( bAtBoundary ? toID : fromID );
            cursor = end;
        }
        result.append( text.substr( cursor ) ); // 찾은 끝(`hit + fromID.size()`)은 글 길이를 넘지 않는다
        return result;
    }

    void AutomationStep::setAttribute( string_view name, string_view value )
    {
        for ( NamedText& attribute : _listAttribute )
        {
            if ( string_view{ attribute._name } == name )
            {
                attribute._value = string( value );
                return;
            }
        }
        _listAttribute.push_back( NamedText{ string( name ), string( value ) } );
    }

    void AutomationStep::expandToken( string_view token, string_view text )
    {
        for ( NamedText& attribute : _listAttribute )
        {
            attribute._value = StringUtil::replace( attribute._value, token, text );
        }
    }

    bool AutomationStep::hasValueContaining( string_view text ) const
    {
        for ( const NamedText& attribute : _listAttribute )
        {
            if ( string_view{ attribute._value }.find( text ) != string_view::npos )
                return true;
        }
        return false;
    }

    string AutomationStep::describe() const
    {
        StringBuilder<constant::buffer::kMax256> resultBuilder;
        resultBuilder.appendFormat( "frame %# <%#> #%#", _frameIndex, _type, _orderInFile + 1 );
        return resultBuilder.toString();
    }

    string AutomationStep::describeError( const Error& error ) const
    {
        StringBuilder<constant::buffer::kMax512> resultBuilder;
        resultBuilder.appendFormat( "%#: %#", describe(), error );
        return resultBuilder.toString();
    }

    expected<void> AutomationStep::readPropertiesOf( void* pParams, const void* pDefaults, const TypeInfo& typeInfo, AttributeScope scope ) const
    {
        // 속성은 파일을 읽을 때 글로 풀어 뒀다 — 원소 하나를 다시 지어 XML 칸 읽기(`XMLFields`)와 같은 규칙으로 읽는다.
        XMLDocument   document;
        const XMLNode node = document.appendRoot( _type.c_str() );
        for ( const NamedText& attribute : _listAttribute )
        {
            if ( XMLFields::isFieldName( typeInfo, attribute._name.c_str() ) == false )
            {
                if ( scope == AttributeScope::DeclaredOnly )
                    continue;
                // `XMLFields` 는 공용 머리(`id` · `type` · 판 · 부모)를 칸이 아니어도 넘긴다. 단계에는 머리가 없으니 여기서 거절한다.
                return unexpected( Error{ Error::Type::InvalidArgument, "unknown attribute", attribute._name } );
            }
            node.setAttribute( attribute._name.c_str(), string_view{ attribute._value } );
        }
        // 단계 위치는 `describeError` 가 붙이므로 결과 글 앞에 짧은 출처 이름만 단다.
        ValidationContext issues;
        if ( XMLFields::readProperties( node, pParams, pDefaults, typeInfo, issues ) )
            return {};
        return unexpected( AutomationScenarioInternal::makeFieldReadError( "attributes do not fit the step", issues ) );
    }

    AutomationScenario::AutomationScenario()
        : _listStep{}
        , _listAdvanceSpan{}
        , _listRenderedAdvanceSpan{}
        , _testParams{}
        , _name{}
        , _sourcePath{}
        , _wallTimeout{ AutomationTimeLimits::kDefaultWallTimeout }
        , _fixedDelta{ constant::time::kDefaultFixedStepSeconds }
        , _timeoutFrames{ AutomationScenarioInternal::kDefaultTimeoutFrames }
        , _startTimeoutFrames{ AutomationScenarioInternal::kDefaultStartTimeoutFrames }
        , _startCondition{ AutomationStartCondition::ScenePlaying }
        , _inputMode{ VirtualInputMode::Exclusive }
        , _bFixedDeltaDeclared{ SW_FALSE }
        , _reservedScenario{ 0 }
    {
    }

    bool AutomationScenario::isAdvanceSimulationFrame( uint32 frameIndex ) const
    {
        for ( const vector<AdvanceSpan>* pListSpan : { &_listAdvanceSpan, &_listRenderedAdvanceSpan } )
        {
            for ( const AdvanceSpan& span : *pListSpan )
            {
                if ( span._firstFrame <= frameIndex && frameIndex < span._firstFrame + span._frameCount )
                    return true;
            }
        }
        return false;
    }

    uint32 AutomationScenario::findAdvanceSimulationFramesStartingAt( uint32 frameIndex ) const
    {
        const AdvanceSpan* pSpan = VectorUtil::findBy<&AdvanceSpan::_firstFrame>( _listAdvanceSpan, frameIndex );
        return pSpan != nullptr ? pSpan->_frameCount : 0;
    }

    uint32 AutomationScenario::findRenderedAdvanceFramesStartingAt( uint32 frameIndex ) const
    {
        const AdvanceSpan* pSpan = VectorUtil::findBy<&AdvanceSpan::_firstFrame>( _listRenderedAdvanceSpan, frameIndex );
        return pSpan != nullptr ? pSpan->_frameCount : 0;
    }

    bool AutomationScenario::hasFrameStartJobAt( size_t firstStepIndex, uint32 frameIndex ) const
    {
        if ( findAdvanceSimulationFramesStartingAt( frameIndex ) > 0 )
            return true;
        for ( size_t stepIndex = firstStepIndex; stepIndex < _listStep.size() && _listStep[stepIndex]._frameIndex <= frameIndex; ++stepIndex )
        {
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( _listStep[stepIndex]._type );
            const bool                        bFrameStart   = pRegistration != nullptr && pRegistration->isFrameStartStep();
            if ( _listStep[stepIndex]._frameIndex == frameIndex && bFrameStart )
                return true;
        }
        return false;
    }

    bool AutomationScenario::hasDrawnResultReaderFrom( size_t firstStepIndex ) const
    {
        for ( size_t stepIndex = firstStepIndex; stepIndex < _listStep.size(); ++stepIndex )
        {
            if ( AutomationScenarioInternal::mayReadDrawnResult( _listStep[stepIndex] ) )
                return true;
        }
        return false;
    }

    bool AutomationScenario::needsDrawnFramesFrom( size_t firstStepIndex ) const
    {
        bool bStable = false; // 앞선 렌더 정착 단계가 기록을 새로 쌓는다 — 뒤의 렌더 읽기는 그 앞 프레임과 상관없다
        for ( size_t stepIndex = firstStepIndex; stepIndex < _listStep.size(); ++stepIndex )
        {
            const AutomationStep&              step          = _listStep[stepIndex];
            const AutomationStepRegistration*  pRegistration = AutomationStepRegistry::find( step._type );
            const AutomationWatchRegistration* pWatch        = AutomationWatchRegistry::findRegistrationForStep( step );
            const bool                         bReadsRender  = AutomationScenarioInternal::mayReadDrawnResult( step );
            const bool                         bReadsHistory = pRegistration != nullptr && pRegistration->_bReadsFrameHistory;
            if ( bReadsRender && bReadsHistory )
                return true;
            const bool bWaitStep    = pRegistration != nullptr && pRegistration->isWaitOnly();
            const bool bStableWatch = pWatch != nullptr && pWatch->_bRenderStableOrder;
            const bool bOwnWait     = pRegistration != nullptr && pRegistration->_bWaitsUntilStable;
            const bool bSelfStable  = ( bWaitStep && bStableWatch ) || bOwnWait;
            if ( bStable || bSelfStable )
                continue;
            // 정착하지 않는 사진(`Assets` · `None`)은 앞에 그린 기록을 그대로 찍는다.
            if ( pRegistration != nullptr && pRegistration->needsRenderStable( step ) )
                bStable = true;
            else if ( bReadsRender )
                return true;
        }
        return false;
    }

    bool AutomationScenario::needsDrawnAdvanceTail( uint32 spanFirstFrame, uint32 tailFrameCount ) const
    {
        // 끝을 스스로 그리는 다음 구간의 첫 프레임 — 그 뒤의 읽기는 그 구간(이나 더 뒤 구간)이 맡는다. 없으면 시나리오 끝까지 본다. 구간은 읽은 순서가 프레임 순서다.
        uint32 readerEndFrame = UINT32_MAX;
        for ( const AdvanceSpan& span : _listAdvanceSpan )
        {
            if ( span._firstFrame > spanFirstFrame && span._frameCount >= tailFrameCount )
            {
                readerEndFrame = span._firstFrame;
                break;
            }
        }
        for ( const AutomationStep& step : _listStep )
        {
            // 단계는 구간 안에 서지 않는다 — 구간의 첫 프레임 뒤에 적힌 단계는 모두 구간 뒤에 돈다.
            const bool bInRange = spanFirstFrame < step._frameIndex && step._frameIndex < readerEndFrame;
            if ( bInRange && AutomationScenarioInternal::mayReadDrawnResult( step ) )
                return true;
        }
        return false;
    }

    bool AutomationScenario::isFollowedByRenderStableStep( size_t stepIndex ) const
    {
        if ( stepIndex + 1 >= _listStep.size() )
            return false;
        const AutomationStep&             next            = _listStep[stepIndex + 1];
        const AutomationStepRegistration* pRegistration   = AutomationStepRegistry::find( next._type );
        const bool                        bNextFrame      = next._frameIndex == _listStep[stepIndex]._frameIndex + 1u;
        const bool                        bWaitsForRender = pRegistration != nullptr && pRegistration->needsRenderStable( next );
        return bNextFrame && bWaitsForRender;
    }

    const AutomationStep* AutomationScenario::findOtherStepAtSameFrame( const AutomationStep& step ) const
    {
        for ( const AutomationStep& otherStep : _listStep )
        {
            if ( &otherStep != &step && otherStep._frameIndex == step._frameIndex )
                return &otherStep;
        }
        return nullptr;
    }

    void AutomationScenario::setOutputFolder( string_view outputFolder )
    {
        for ( AutomationStep& step : _listStep )
        {
            step.expandToken( kAutomationOutputToken, outputFolder );
        }
    }

    expected<void> AutomationScenario::loadFromPath( const AssetID& assetID, const AutomationLoadRequest& loadRequest )
    {
        const string_view path = assetID.view();
        XMLDocument       doc;
        if ( DataDocumentUtil::loadAsset( doc, assetID ) == false )
        {
            // 단계를 가른다 — 읽기(`[read]`, 에셋 ID 가 안 풀린다)와 XML 문법(`[xml]`)은 고치는 곳이 다르다. 형식 검사(`parse`)의 오류는 그 문장이 말한다.
            if ( AssetIO::hasAsset( assetID ) )
                return unexpected( Error{ Error::Type::InvalidArgument, "[xml] the scenario is not well-formed XML", doc.getLastError() } );
            return unexpected( Error{ Error::Type::NotFound, "[read] the scenario file was not found", AutomationScenarioInternal::describeReadFailure( path ) } );
        }
        return parse( doc.saveToString(), path, loadRequest );
    }

    expected<void> AutomationScenario::parseRoot( const XMLNode& root )
    {
        using Internal                              = AutomationScenarioInternal;
        const expected<AutomationScenarioRoot> read = Internal::readElement<AutomationScenarioRoot>( root, &XMLFields::isChildReadByCaller );
        if ( read.has_value() == false )
            return unexpected( read.error() );
        const AutomationScenarioRoot& attributes = *read;

        _name = attributes._name;
        if ( _name.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "<Scenario> needs a name", _sourcePath } );
        if ( attributes._fixedDelta.has_value() )
        {
            if ( *attributes._fixedDelta <= 0.0f )
                return unexpected( Error{ Error::Type::InvalidArgument, "fixedDelta must be a positive number" } );
            _fixedDelta          = *attributes._fixedDelta;
            _bFixedDeltaDeclared = SW_TRUE;
        }
        _timeoutFrames      = attributes._timeoutFrames.value_or( _timeoutFrames );
        _startTimeoutFrames = attributes._startTimeoutFrames.value_or( _startTimeoutFrames );
        if ( attributes._wallTimeout.has_value() )
        {
            // 0 이나 음수로 상한을 끄지 못한다 — 끝나지 않는 시나리오가 테스트의 프로세스 시한(보고 없는 kill)까지 가는 것이 이 값이 막는 결함이다.
            // 상한은 시계 보류 시한(`AutomationTimeLimits`)보다 짧아야 한다 — 그 이상이면 프로세스 시한이 먼저 죽여 보고가 없다. 모든 시나리오 파일을 읽는 데이터 테스트가 이 자리에서 잡는다.
            const Duration timeout  = *attributes._wallTimeout;
            const bool     bInRange = Duration::zero() < timeout && timeout < AutomationTimeLimits::kClockHoldTimeout;
            if ( bInRange == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "wallTimeout must be a positive number of seconds below the clock-hold timeout (AutomationTimeLimits::kClockHoldTimeout)" } );
            _wallTimeout = timeout;
        }
        _startCondition = attributes._startCondition.value_or( _startCondition );
        if ( attributes._inputMode == "mixed" )
            _inputMode = VirtualInputMode::Mixed;
        else if ( attributes._inputMode == "exclusive" )
            _inputMode = VirtualInputMode::Exclusive;
        else if ( attributes._inputMode.empty() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "unknown input mode (exclusive | mixed)", attributes._inputMode } );
        _testParams._bRequiresForeground  = attributes._bRequiresForeground.value_or( _testParams._bRequiresForeground );
        _testParams._bRequiresEditor      = attributes._bRequiresEditor.value_or( _testParams._bRequiresEditor );
        _testParams._bPresents            = attributes._bPresents.value_or( _testParams._bPresents );
        _testParams._bKeepsPresentCapture = attributes._bKeepsPresentCapture.value_or( _testParams._bKeepsPresentCapture );
        _testParams._bAllowsShaderCompile = attributes._bAllowsShaderCompile.value_or( _testParams._bAllowsShaderCompile );
        if ( attributes._requiredModules.has_value() )
        {
            _testParams._listRequiredModule = StringUtil::splitToStrings( *attributes._requiredModules, ",", StringUtil::kSplitTrimDropEmpty );
            if ( _testParams._listRequiredModule.empty() )
                return unexpected( Error{ Error::Type::InvalidArgument, "needsModule needs at least one module name (comma separated)" } );
        }
        return {};
    }

    expected<AutomationStep> AutomationScenario::parseStepNode( const XMLNode& stepNode ) const
    {
        const string_view type = stepNode.getName();
        if ( type.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "<Scenario> holds text - only step elements may sit there", _sourcePath } );
        if ( stepNode.findChild().isValid() )
            return unexpected( Error{ Error::Type::InvalidArgument, "a step has child elements - steps are flat, written in the order they run", type } );
        AutomationStep step{};
        step._type = string( type );
        // 속성 이름은 단계 종류가 정한다 — 열린 이름 목록으로 받고 단계 처리기가 제 구조체로 읽는다.
        ValidationContext issues;
        const auto [attributes, bAttributesRead] = XMLFields::readProperties<AutomationStepAttributes>( stepNode, issues );
        if ( bAttributesRead == false )
            return unexpected( AutomationScenarioInternal::makeFieldReadError( "a step attribute cannot be read", issues ) );
        for ( const NamedText& attribute : attributes._listAttribute )
        {
            step.setAttribute( attribute._name, attribute._value );
        }
        return step;
    }

    expected<void> AutomationScenario::parseChildren( const XMLNode& root )
    {
        using Internal           = AutomationScenarioInternal;
        uint32 orderInFile       = 0;
        uint32 frameCursor       = 0;     ///< 지금까지 `<AdvanceSimulation>` 이 흘린 프레임 — 단계는 적은 순서대로 이 프레임에 돈다
        bool   bCursorFrameUsed  = false; ///< 지금 프레임에 이미 단계가 있다
        bool   bFrameEndAtCursor = false; ///< 지금 프레임에 틱 뒤 단계(판정 · 사진)가 이미 있다
        /// 마지막 `render="true"` 진행 뒤 첫 단계의 순번 — 그 뒤에 읽는 단계가 있으면 앞선 진행에도 있다
        optional<size_t> renderedAdvanceEnd;
        /// 짧은 `<Tap>` 이 누른 슬롯과 떼는 프레임 — 같은 슬롯의 다음 입력은 그 뒤에 든다
        struct TappedKey
        {
            string _key{}; ///< 슬롯 글. `<Action>` 은 액션 이름
            uint32 _releaseFrame{ 0 };
        };
        vector<TappedKey> listTappedKey;
        /// 폰을 모는 단계(`<Intent>`)가 도는 프레임과 끝난 뒤 프레임
        struct DrivenPawn
        {
            string _pawn{};
            uint32 _startFrame{ 0 };
            uint32 _endFrame{ 0 };
        };
        vector<DrivenPawn> listDrivenPawn;
        for ( const XMLNode atNode : root.children() )
        {
            const string_view elementName = atNode.getName();
            if ( atNode.isNamed( "Load" ) )
                continue; // 규모가 다른 값의 자리 표시를 정하므로 먼저 읽었다(`parseLoad`)
            if ( atNode.isNamed( "Scratch" ) )
            {
                // 칸은 리플렉션 구조체가 정한다 — 원본 폴더는 경로 칸(`DataPath`)이라 참조 검사 · 옮기기가 따라간다.
                auto [params, bParamsRead] = XMLFields::readPropertiesAndReport<AutomationScratchParams>( atNode, _sourcePath );
                if ( bParamsRead == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "<Scratch> needs from=\"<source folder>\" and as=\"<scratch domain>/<folder>\"", _sourcePath } );
                AutomationScratchFolder folder;
                folder._sourceID     = params._from.isSet() ? params._from.get() : string{};
                folder._scratchID    = std::move( params._as );
                expected<void> valid = ValidationContext::validateToExpected( folder, {} );
                if ( valid.has_value() == false )
                    return valid;
                _testParams._listScratchFolder.push_back( std::move( folder ) );
                continue;
            }
            if ( atNode.isNamed( "AllowLog" ) )
            {
                // 허용은 시나리오 안에 사유와 함께 둔다(예전의 전역 허용 목록 대신). 와일드카드 · 빈 사유는 받지 않는다.
                const expected<AutomationAllowLogParams> allow = Internal::readElement<AutomationAllowLogParams>( atNode );
                if ( allow.has_value() == false )
                    return unexpected( allow.error() );
                const bool bValid = allow->_id.empty() == false && allow->_reason.empty() == false && allow->_id.find_first_of( "*?" ) == string::npos;
                if ( bValid == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "<AllowLog> needs exactly id=\"<log id>\" and reason=\"<why it is allowed>\" (no wildcard)", allow->_id } );
                _testParams._listAllowedLog.push_back( NamedText{ allow->_id, allow->_reason } );
                continue;
            }
            if ( atNode.isNamed( "Launch" ) )
            {
                expected<void> launch = Internal::readLaunchVariable( atNode, _testParams._listLaunchVariable );
                if ( launch.has_value() == false )
                    return launch;
                continue;
            }
            if ( atNode.isNamed( "At" ) )
            {
                return unexpected( Error{ Error::Type::Unsupported,
                                          "<At frame> is gone - write the steps in the order they run and put <WaitUntil> where something must finish and <AdvanceSimulation frames=\"N\"/> where simulated time itself is the test",
                                          _sourcePath } );
            }
            if ( atNode.isNamed( "Wait" ) )
            {
                return unexpected( Error{ Error::Type::Unsupported,
                                          "<Wait> is gone - put <WaitUntil> where something must finish, <AdvanceSimulation frames=\"N\"/> where simulated time itself is the test "
                                          "and <AdvanceSimulation frames=\"N\" render=\"true\"/> where every drawn frame is the test (frame time · load windows)",
                                          _sourcePath } );
            }
            if ( atNode.isNamed( "AdvanceSimulation" ) )
            {
                const expected<AutomationAdvanceSimulationParams> advance = Internal::readAdvanceSimulation( atNode, _bFixedDeltaDeclared == SW_TRUE );
                if ( advance.has_value() == false )
                    return unexpected( advance.error() );
                // 진행 구간은 앞 단계가 돈 프레임 뒤부터 다음 단계가 도는 프레임 앞까지다 — 단계가 도는 프레임(판정 · 사진)은 늘 보통 프레임이다.
                // 모두 그리는 진행(`render="true"`)의 프레임은 보통 프레임이라 목록을 따로 둔다 — 재지 않는 부하 실행만 그 구간의 걸음을 묶고 일부만 그린다.
                const uint32           firstFrame = bCursorFrameUsed ? frameCursor + 1u : frameCursor;
                const expected<uint32> endFrame   = Internal::advanceCursor( frameCursor, advance->_frames ); // 다음 단계의 프레임(빼고)
                if ( endFrame.has_value() == false )
                    return unexpected( endFrame.error() );
                if ( advance->_bRender )
                    renderedAdvanceEnd = _listStep.size();
                if ( *endFrame > firstFrame )
                    ( advance->_bRender ? _listRenderedAdvanceSpan : _listAdvanceSpan ).push_back( AdvanceSpan{ firstFrame, *endFrame - firstFrame } );
                frameCursor       = *endFrame;
                bCursorFrameUsed  = false;
                bFrameEndAtCursor = false;
                continue;
            }
            // 기다리기만 하는 단계(`<WaitUntil>` · `<EditorWaitStable>`)는 조건이 설 때까지 시계를 붙잡는다 — 붙잡힌 프레임의 다른 단계(입력 · 입력 전 단계)가 다시 돌지
            // 않게 제 프레임을 혼자 갖는다. 앞 단계가 이 프레임에 있으면 다음 프레임으로 가고, 뒤 단계는 그다음 프레임에서 돈다(적은 순서는 그대로다 — 쓰는 사람이 프레임을 셀
            // 일이 없다). 등록 모양으로 가린다(`isWaitOnly`) — 단계를 등록한 모듈이 없는 프로세스에서는 모르는 단계라 시작 검사가 먼저 막는다.
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( elementName );
            const bool                        bWaitUntil    = pRegistration != nullptr && pRegistration->isWaitOnly();
            // 프레임 처음에 도는 단계(입력 · 입력 전 단계)를 그 프레임의 틱 뒤 단계(판정) 아래에 적으면 판정보다 먼저 돈다 — 다음 프레임으로 넘긴다(적은 순서가 곧 도는 순서다).
            // 예전에는 쓰는 사람이 사이에 `<Wait frames="1"/>` 를 넣어야 했다(`AutomationStepValidation::validateStepPhaseOrder` 가 거절했다).
            const bool bRunsAtFrameStart  = pRegistration != nullptr && pRegistration->isFrameStartStep();
            const bool bWaitSharesFrame   = bWaitUntil && bCursorFrameUsed;
            const bool bStartsAfterEnding = bRunsAtFrameStart && bFrameEndAtCursor;
            if ( bWaitSharesFrame || bStartsAfterEnding )
            {
                const expected<uint32> nextFrame = Internal::advanceCursor( frameCursor, 1 );
                if ( nextFrame.has_value() == false )
                    return unexpected( nextFrame.error() );
                frameCursor       = *nextFrame;
                bFrameEndAtCursor = false;
            }
            // 떼기 전(또는 떼는 프레임)의 같은 슬롯 누름은 눌린 채로 합쳐져 새 누름이 되지 않는다 — 떼는 프레임 다음으로 넘긴다. 다른 슬롯은 한 프레임에 함께 든다(조합 키).
            expected<AutomationStep> stepRead = parseStepNode( atNode );
            if ( stepRead.has_value() == false )
                return unexpected( std::move( stepRead ).error() );
            AutomationStep& step = *stepRead;
            // 여기서 못 읽은 값은 단계의 시작 검사가 거절하므로 기본값으로 센다.
            const bool             bPressesAction = pRegistration != nullptr && pRegistration->_bPressesAction;
            const bool             bPressDuration = pRegistration != nullptr && pRegistration->_bPressDuration;
            AutomationActionParams action{};
            uint32                 tapHold = 1;
            string                 pressKey;
            if ( bPressesAction )
            {
                const expected<AutomationActionParams> read = step.readPart<AutomationActionParams>();
                if ( read.has_value() )
                    action = *read;
                pressKey = action._name;
            }
            else if ( bPressDuration )
            {
                const expected<AutomationSlotStepParams> read = step.readPart<AutomationSlotStepParams>();
                if ( read.has_value() )
                {
                    pressKey = read->_slot;
                    tapHold  = read->_hold;
                }
            }
            else
            {
                const expected<AutomationSlotParams> read = step.readPart<AutomationSlotParams>();
                if ( read.has_value() )
                    pressKey = read->_slot;
            }
            for ( const TappedKey& tapped : listTappedKey )
            {
                if ( tapped._key != pressKey || tapped._releaseFrame < frameCursor )
                    continue;
                const expected<uint32> nextFrame = Internal::advanceCursor( tapped._releaseFrame, 1 );
                if ( nextFrame.has_value() == false )
                    return unexpected( nextFrame.error() );
                frameCursor       = *nextFrame;
                bFrameEndAtCursor = false;
            }
            // 같은 폰의 `<Intent>` 둘이 한 프레임에 들면 뒤 것이 앞 트랙을 덮어 앞 것이 한 틱도 돌지 않는다 — 앞 것이 끝난 프레임으로 넘긴다.
            const bool                bDrivesPawn = pRegistration != nullptr && pRegistration->_bDrivesPawn;
            AutomationPawnDriveParams drive{};
            if ( bDrivesPawn )
            {
                const expected<AutomationPawnDriveParams> read = step.readPart<AutomationPawnDriveParams>();
                if ( read.has_value() )
                    drive = *read;
                for ( const DrivenPawn& driven : listDrivenPawn )
                {
                    if ( driven._pawn != drive._pawn || driven._startFrame != frameCursor )
                        continue;
                    frameCursor       = driven._endFrame;
                    bFrameEndAtCursor = false;
                }
            }
            step._frameIndex  = frameCursor;
            step._orderInFile = orderInFile++;
            _listStep.push_back( std::move( step ) );
            if ( bDrivesPawn )
            {
                const expected<uint32> endFrame = Internal::advanceCursor( frameCursor, drive._frames );
                if ( endFrame.has_value() == false )
                    return unexpected( endFrame.error() );
                listDrivenPawn.push_back( DrivenPawn{ drive._pawn, frameCursor, *endFrame } );
            }
            bCursorFrameUsed  = true;
            bFrameEndAtCursor = bFrameEndAtCursor || ( pRegistration != nullptr && bWaitUntil == false && bRunsAtFrameStart == false );
            // `<Tap hold="N">`(누르는 길이를 받는 단계, `_bPressDuration`)은 누른 프레임부터 N 프레임 뒤에 뗀다 — 뒤 단계를 떼는 프레임으로 넘긴다. 안 넘기면 뒤 단계가
            // 누르는 동안에 돌고, 같은 슬롯의 다음 `<Tap>` 은 아직 눌린 키를 다시 눌러 새 누름이 되지 않았다(일시정지 메뉴의 둘째 Esc 가 닫지 못함 — cutscene_trigger).
            // hold 1 은 다른 단계를 밀지 않고, 같은 슬롯만 위에서 넘긴다(연달은 `<Tap slot="Key.B">` 아홉 번이 한 번으로 합쳐졌다).
            if ( bPressDuration )
            {
                if ( tapHold > 1 )
                {
                    // 떼는 프레임(+hold)의 다음 — 같은 프레임의 떼기 · 누르기는 장치가 눌린 채로 끝난다
                    const expected<uint32> releasedFrame = Internal::advanceCursor( frameCursor, static_cast<uint64>( tapHold ) + 1u );
                    if ( releasedFrame.has_value() == false )
                        return unexpected( releasedFrame.error() );
                    frameCursor       = *releasedFrame;
                    bCursorFrameUsed  = false;
                    bFrameEndAtCursor = false;
                }
                else
                {
                    const expected<uint32> releaseFrame = Internal::advanceCursor( frameCursor, 1 );
                    if ( releaseFrame.has_value() == false )
                        return unexpected( releaseFrame.error() );
                    listTappedKey.push_back( TappedKey{ pressKey, *releaseFrame } );
                }
            }
            // `<Action>` 은 뒤 단계를 밀지 않고 같은 액션의 다음 누름만 떼는 프레임 뒤로 넘긴다(Tap 과 같은 합쳐짐).
            // shortcut: `holdTime` · `intervalTime`(초)은 세지 않는다. 그 뒤에 같은 액션을 바로 누르는 시나리오가 생기면 프레임으로 바꿔 센다.
            if ( bPressesAction )
            {
                const uint32           hold         = MathUtil::max( action._hold.value_or( 1u ), 1u );
                const uint32           interval     = action._interval.value_or( 0u );
                const uint64           repeatFrames = static_cast<uint64>( MathUtil::max( action._count, 1u ) - 1u ) * ( interval > 0 ? interval : hold + 1u );
                const expected<uint32> releaseFrame = Internal::advanceCursor( frameCursor, repeatFrames + hold );
                if ( releaseFrame.has_value() == false )
                    return unexpected( releaseFrame.error() );
                listTappedKey.push_back( TappedKey{ pressKey, *releaseFrame } );
            }
            if ( bWaitUntil )
            {
                const expected<uint32> nextFrame = Internal::advanceCursor( frameCursor, 1 );
                if ( nextFrame.has_value() == false )
                    return unexpected( nextFrame.error() );
                frameCursor       = *nextFrame;
                bCursorFrameUsed  = false;
                bFrameEndAtCursor = false;
            }
        }
        // `<Load>` 측정 창은 그린 프레임의 시간이 내용이다. 그 밖에는 그린 결과를 읽는 단계가 뒤에 있어야 한다.
        const bool bRenderedUnread = renderedAdvanceEnd.has_value() && hasDrawnResultReaderFrom( *renderedAdvanceEnd ) == false;
        if ( bRenderedUnread && _testParams._load.has_value() == false )
        {
            return unexpected( Error{ Error::Type::InvalidArgument,
                                      "<AdvanceSimulation render=\"true\"> draws frames nothing reads - drop render=\"true\", read the drawn result afterwards (a Render watch or step), "
                                      "or declare <Load> when frame time is the test",
                                      _sourcePath } );
        }
        return {};
    }

    expected<void> AutomationScenario::parse( string_view xmlText, string_view sourceName, const AutomationLoadRequest& loadRequest )
    {
        expected<void> result{};
        if ( StagedRead::into( *this, [&]( AutomationScenario& staged )
        {
            result = staged.parseDocument( xmlText, sourceName, loadRequest );
            return result.has_value();
        } ) == false )
            return result;
        return {};
    }

    expected<void> AutomationScenario::parseDocument( string_view xmlText, string_view sourceName, const AutomationLoadRequest& loadRequest )
    {
        _sourcePath = sourceName.empty() ? string( "<memory>" ) : string( sourceName );

        XMLDocument doc;
        if ( doc.parse( xmlText, sourceName ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "[xml] the scenario is not well-formed XML", doc.getLastError() } );
        const XMLNode root = doc.getRoot( nullptr );
        if ( root.isValid() == false || root.isNamed( "Scenario" ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the root element must be <Scenario>", _sourcePath } );

        // 규모를 먼저 정하고 루트와 자식의 값에서 자리 표시를 바꾼다 — 뒤의 읽기는 바뀐 글만 본다(단계는 평평해 자식 한 층이 전부다).
        expected<void> loadRead = parseLoad( root, loadRequest );
        if ( loadRead.has_value() == false )
            return loadRead;
        expected<void> rootExpanded = AutomationScaleText::expandAttributes( root, _testParams._loadScale );
        if ( rootExpanded.has_value() == false )
            return rootExpanded;
        for ( const XMLNode child : root.children() )
        {
            expected<void> childExpanded = AutomationScaleText::expandAttributes( child, _testParams._loadScale );
            if ( childExpanded.has_value() == false )
                return childExpanded;
        }

        // 루트 속성: 모르는 속성은 읽기 오류다(오타가 기본값으로 조용히 바뀌지 않게 한다).
        expected<void> rootRead = parseRoot( root );
        if ( rootRead.has_value() == false )
            return rootRead;

        expected<void> children = parseChildren( root );
        if ( children.has_value() == false )
            return children;
        // 프레임 순이다(같은 프레임은 파일 순이며 안정 정렬이다).
        VectorUtil::sort<SortStability::Stable>( _listStep, []( const AutomationStep& lhs, const AutomationStep& rhs )
        {
            return lhs._frameIndex < rhs._frameIndex;
        } );
        // 부하 시나리오는 측정 창이 끝낸다 — `<Pass/>` 가 있으면 창이 닫히기 전에 프로세스가 끝나 보고가 없다.
        const bool bLoad           = _testParams._load.has_value();
        uint32     loadWindowCount = 0;
        bool       bEveryStepKnown = true;
        for ( const AutomationStep& step : _listStep )
        {
            if ( step.hasValueContaining( string{ kAutomationOutputFolder }.append( "/" ) ) ) // 시나리오 글 안의 직접 표기를 찾는다. 폴더 이름만 있는 값(열거 글)은 경로가 아니다
            {
                return unexpected( Error{ Error::Type::InvalidArgument,
                                          "write the run's output folder as {out} (kAutomationOutputToken) - a literal path has no process suffix, so runs side by side (one per backend) "
                                          "overwrite each other's files",
                                          step.describe() } );
            }
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( step._type );
            if ( pRegistration == nullptr )
            {
                bEveryStepKnown = false;
                continue;
            }
            if ( bLoad && pRegistration->_bEndsWithPass )
                return unexpected( Error{ Error::Type::InvalidArgument, "a scenario with <Load> ends when its measurement window closes - remove <Pass/>", step.describe() } );
            if ( pRegistration->_bLoadWindowBegin == false )
                continue;
            if ( bLoad == false || loadWindowCount > 0 )
                return unexpected( Error{ Error::Type::InvalidArgument, "<BeginLoadWindow/> needs <Load> and appears once", step.describe() } );
            ++loadWindowCount;
        }
        // 창이 열리지 않으면 끝나지 않는다. 단계를 등록한 모듈이 없는 프로세스는 어느 단계가 창을 여는지 모르므로 묻지 않는다(시작 검사가 모르는 단계를 막는다).
        const bool bWindowStepMissing = bEveryStepKnown && loadWindowCount == 0;
        if ( bLoad && bWindowStepMissing )
            return unexpected( Error{ Error::Type::InvalidArgument, "<Load> needs one <BeginLoadWindow/> after the setup steps", _sourcePath } );
        // 프레임 시한은 적은 프레임(고정 대기 · 단계)만 센다 — 붙잡는 대기는 저마다 제 시한이 있다. 그래서 마지막 단계가 시한 밖이면 실행 전에 늘 지는 파일이다.
        const bool bLastStepPastTimeout = bLoad == false && _listStep.empty() == false && _listStep.back()._frameIndex > _timeoutFrames;
        if ( bLastStepPastTimeout )
        {
            utf8 arrFrames[constant::buffer::kMax64]{};
            formatstring( arrFrames, constant::buffer::kMax64, " at frame %#, timeoutFrames %#", _listStep.back()._frameIndex, _timeoutFrames );
            return unexpected( Error{ Error::Type::InvalidArgument, "the last step is past timeoutFrames (the limit counts written frames - fixed waits and steps; each held wait keeps its own limit)",
                                      _listStep.back().describe() }
                                   .appendDetail( arrFrames ) );
        }
        return {};
    }

    expected<uint32> AutomationLoad::selectScale( uint32 requestedScale ) const
    {
        uint64 previous = 0;
        uint64 selected = 0;
        for ( const string& scaleText : StringUtil::splitToStrings( _scales, ",", StringSplitParams{ ._bTrim = true } ) )
        {
            uint64     scale      = 0;
            const bool bAscending = StringUtil::parseDecimalDigits( scaleText, scale, MathUtil::kMaxInt32 ) && scale > previous;
            if ( bAscending == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "<Load scales> must be positive whole numbers in ascending order (comma separated)", _scales } );
            const bool bWanted = requestedScale == 0 ? previous == 0 : scale == requestedScale;
            if ( bWanted )
                selected = scale;
            previous = scale;
        }
        if ( selected == 0 )
            return unexpected( Error{ Error::Type::InvalidArgument, "the requested scale is not in <Load scales>", to_string( requestedScale ) }.appendDetail( " not in " ).appendDetail( _scales ) );
        return static_cast<uint32>( selected );
    }

    vector<uint32> AutomationLoad::collectRemainingScales( const AutomationLoadRequest& request ) const
    {
        vector<uint32> listLater;
        if ( request._scale != 0 || request._bCheckOnly )
            return listLater;
        const vector<string> listScaleText = StringUtil::splitToStrings( _scales, ",", StringSplitParams{ ._bTrim = true } );
        for ( size_t index = 1; index < listScaleText.size(); ++index )
        {
            uint64 scale = 0;
            if ( StringUtil::parseDecimalDigits( listScaleText[index], scale, MathUtil::kMaxInt32 ) ) // 모양은 읽을 때 `selectScale` 이 검사했다
                listLater.push_back( static_cast<uint32>( scale ) );
        }
        return listLater;
    }

    expected<void> AutomationScenario::parseLoad( const XMLNode& root, const AutomationLoadRequest& loadRequest )
    {
        const XMLNode node = root.findChild( "Load" );
        if ( node.isValid() == false )
        {
            if ( loadRequest._scale != 0 || loadRequest._frames != 0 )
                return unexpected( Error{ Error::Type::InvalidArgument, "a load scale or frame count was given but the scenario has no <Load>", _sourcePath } );
            return {};
        }
        if ( node.findNextSibling( "Load" ).isValid() )
            return unexpected( Error{ Error::Type::AlreadyExists, "only one <Load> may sit under <Scenario>", _sourcePath } );
        expected<AutomationLoad> load = AutomationScenarioInternal::readElement<AutomationLoad>( node );
        if ( load.has_value() == false )
            return unexpected( load.error() );
        const vector<string> listScope     = StringUtil::splitToStrings( load->_scope, ",", StringSplitParams{ ._bTrim = true } );
        const bool           bScopesFilled = listScope.empty() == false && VectorUtil::allOf( listScope, []( const string& scopeName )
        { return scopeName.empty() == false; } );
        if ( bScopesFilled == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "<Load scope> needs profile scope names without empty items (comma separated)", load->_scope } );
        const expected<uint32> scale = load->selectScale( loadRequest._scale );
        if ( scale.has_value() == false )
            return unexpected( scale.error() );
        if ( loadRequest._frames != 0 )
            load->_frames = loadRequest._frames;
        _testParams._loadScale = *scale;
        _testParams._load      = std::move( *load );
        return {};
    }
} // namespace sw

#include "AutomationScenario.cpp.gen.inl"
