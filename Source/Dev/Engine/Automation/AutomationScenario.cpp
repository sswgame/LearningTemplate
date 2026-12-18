#include "pch.h"

#include "Dev/Engine/Automation/AutomationScenario.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Automation/AutomationStepParams.h"
#include "Dev/Engine/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Console/DevCommandRegistrySubsystem.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Config/NetEmulationPresetTable.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/Pack/PackManager.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Foundation/Network/Transport/NetEmulationTransport.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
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
                const optional<DiskPath>                 looseFile = engine::getSubsystem<AssetPaths>().findLooseFile( path );
                const string                             loosePath = looseFile.has_value() ? looseFile->str() : string{};
                const AssetManager* const                pAssets   = engine::findSubsystem<AssetManager>();
                const bool                               bPackOnly = pAssets != nullptr && pAssets->getPackManager().allowsLooseFiles() == false;
                StringBuilder<constant::buffer::kMax512> reason;
                reason.appendFormat( "[read] not found (content root '%#', working folder '%#', ", engine::getSubsystem<AssetPaths>().getRootFolderPath().str(), FileUtil::getCurrentPath().str() );
                if ( loosePath.empty() )
                    reason.append( "loose file unresolved" );
                else
                    reason.appendFormat( "loose file '%#' is not a file", loosePath );
                reason.append( bPackOnly ? ", this build reads packs only and the id is in none of them)" : ", the id is in none of the mounted packs)" );
                return string( reason.view() );
            }

            /** @brief 속성 값이 틀렸다는 오류입니다. 대상은 `이름='값'` 입니다. */
            [[nodiscard]] static Error makeValueError( const utf8* pMessage, string_view name, string_view value )
            {
                return Error{ ErrorKind::InvalidArgument, pMessage, name }.appendDetail( "='" ).appendDetail( value ).appendDetail( "'" );
            }

            /** @brief 음이 아닌 정수 속성을 읽습니다. 형식이 틀리면 그 이유입니다. */
            [[nodiscard]] static expected<uint32> readUint( const utf8* pValue, const utf8* pName )
            {
                int32 value = 0;
                if ( DevCommandRegistrySubsystem::readIntArgument( string_view{ pValue }, 0, MathUtil::kMaxInt32, value ) == false )
                    return unexpected( makeValueError( "must be a non-negative integer", pName, pValue ) );
                return static_cast<uint32>( value );
            }

            /**
             * @brief 프레임 자리 @p cursor 를 @p frames 만큼 옮긴 자리입니다. `MathUtil::kMaxInt32` 를 넘으면 오류입니다.
             * @details 단계 프레임은 uint32 라 맨 덧셈은 말없이 감겨 뒤 단계가 앞 프레임에 선다. 상한을 int32 끝으로 두어 `+ 1` 도 감기지 않는다.
             */
            [[nodiscard]] static expected<uint32> advanceCursor( uint32 cursor, uint64 frames )
            {
                const uint64 next = static_cast<uint64>( cursor ) + frames;
                if ( next > static_cast<uint64>( MathUtil::kMaxInt32 ) )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "the scenario runs past the last frame index (the <AdvanceSimulation frames> and hold lengths add up too far)" } );
                return static_cast<uint32>( next );
            }

            /** @brief 불리언 속성을 읽습니다(철자 표는 `StringUtil::tryParseBool`). 읽지 못하면 그 이유입니다. */
            [[nodiscard]] static expected<bool> readBool( const utf8* pName, const utf8* pValue )
            {
                bool value = false;
                if ( StringUtil::tryParseBool( string_view{ pValue }, value ) == false )
                    return unexpected( makeValueError( "must be a boolean (true or false)", pName, pValue ) );
                return value;
            }

            /** @brief `<AdvanceSimulation>` 하나의 읽은 값입니다. */
            struct AdvanceRead
            {
                uint32 _frames{ 0 };
                bool   _bRender{ false }; ///< `render="true"` — 모든 프레임을 그린다.
            };

            /**
             * @brief `<AdvanceSimulation frames="N" [render="true"]/>` 를 읽습니다. 시뮬레이션을 고정 프레임 N 개 진행합니다 — 시간 자체가 테스트 내용인 구간(누른 채인 구간 · 이동 거리 ·
             *        "다음 프레임에" 단언 · 프레임 경계 맞추기 · 사진 앞 진행 · "아무 일도 안 일어난다" 를 본 뒤의 `<Expect>`)에만 쓴다. 무엇이 끝나기를 기다리는 것은 `<WaitUntil>`(시한은 넘으면 실패)이다.
             * @details 고정 프레임 시간이 있는 시나리오(루트 `fixedDelta`)만 받는다 — 벽시계로 도는 시나리오에서 N 프레임은 몇 초인지 정해지지 않는다.
             *          기본은 그리지 않고 진행하고 마지막 몇 프레임만 그린다(수는 `Config/Dev/DevConfig.json:_goldenImage` 의 `_advanceDrawnFrames` — 실행기가 정한다, TAA 기록 · 노출 적응 · GPU 입자가 사진 전에 자리 잡게).
             *          `render="true"` 는 모든 프레임을 그린다 — 그린 프레임 자체가 내용인 구간(프레임 시간 측정 · 부하 측정 창 · 그리지 않는 진행과 견줄 기준 · 에디터 UI 가 그려야 도는 입력).
             *          언리얼 기능 테스트의 `FWaitForFrames` 잠복 명령 · 유니티 테스트의 `yield return new WaitForFixedUpdate()` 반복 · Godot GUT 의 `simulate( obj, N, delta )` 와 같은 자리다.
             *          예전의 `<Wait frames>` 는 그리며 흘리는 진행이었다 — 이제 `render="true"` 가 그 자리다(V3 `render=false` 결정을 기본값으로 뒤집었다).
             */
            [[nodiscard]] static expected<AdvanceRead> readAdvanceSimulation( const XMLNode& node, bool bFixedDeltaDeclared )
            {
                if ( bFixedDeltaDeclared == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "<AdvanceSimulation> needs a fixed frame time - set fixedDelta on <Scenario> without realTime (frames on the wall clock have no fixed length)" } );
                AdvanceRead read{};
                bool        bFramesGiven = false;
                for ( XMLAttribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                {
                    const string_view name = attribute.getName();
                    if ( name == "frames" )
                    {
                        const expected<uint32> frames = readUint( attribute.getValue(), "frames" );
                        if ( frames.has_value() == false )
                            return unexpected( frames.error() );
                        read._frames = *frames;
                        bFramesGiven = true;
                    }
                    else if ( name == "render" )
                    {
                        const expected<bool> bRender = readBool( "render", attribute.getValue() );
                        if ( bRender.has_value() == false )
                            return unexpected( bRender.error() );
                        read._bRender = *bRender;
                    }
                    else
                    {
                        return unexpected( Error{ ErrorKind::InvalidArgument, "unknown <AdvanceSimulation> attribute (frames · render)", name } );
                    }
                }
                if ( bFramesGiven == false || read._frames == 0 )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "<AdvanceSimulation> needs frames=\"N\" (more than zero)" } );
                return read;
            }

            /**
             * @brief `<Launch variable="gv_…" value="…"/>` 하나를 읽어 @p inoutList 에 더합니다.
             * @details 값은 명령줄 토큰 하나가 되므로 공백 · 따옴표를 받지 않는다. 같은 변수를 두 번 적으면 어느 쪽이 이기는지 모호하므로 오류다.
             */
            [[nodiscard]] static expected<void> readLaunchVariable( const XMLNode& node, vector<AutomationAttribute>& inoutList )
            {
                AutomationAttribute entry{};
                for ( XMLAttribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
                {
                    const string_view name = attribute.getName();
                    if ( name == "variable" )
                        entry._name = attribute.getValue();
                    else if ( name == "value" )
                        entry._value = attribute.getValue();
                    else
                        return unexpected( Error{ ErrorKind::InvalidArgument, "<Launch> has an unknown attribute (variable · value)", name } );
                }
                const bool bWellFormed = StringUtil::startsWith( entry._name, "gv_" ) && entry._value.empty() == false && entry._value.find_first_of( " 	\"'" ) == string::npos;
                if ( bWellFormed == false )
                    return unexpected( makeValueError( "<Launch> needs variable=\"gv_…\" and a value without spaces or quotes", entry._name, entry._value ) );
                for ( const AutomationAttribute& declared : inoutList )
                {
                    if ( declared._name == entry._name )
                        return unexpected( Error{ ErrorKind::AlreadyExists, "<Launch> declares the variable twice", entry._name } );
                }
                inoutList.push_back( std::move( entry ) );
                return {};
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    AbsolutePath makeAutomationOutputFolderPath()
    {
        return ProcessRoots::get()._saved.join( "Automation" ); // `kAutomationOutputFolder` 의 디스크 자리 - 작업 폴더가 아니라 실행 산출물 루트다
    }

    const string* AutomationStep::findAttribute( string_view name ) const
    {
        for ( const AutomationAttribute& attribute : _listAttribute )
        {
            if ( string_view{ attribute._name } == name )
                return &attribute._value;
        }
        return nullptr;
    }

    string AutomationStep::describe() const
    {
        StringBuilder<constant::buffer::kMax256> resultBuilder;
        resultBuilder.appendFormat( "frame %# <%#> #%#", _frameIndex, _kind, _orderInFile + 1 );
        return string( resultBuilder.view() );
    }

    string AutomationStep::describeError( const Error& error ) const
    {
        StringBuilder<constant::buffer::kMax512> resultBuilder;
        resultBuilder.appendFormat( "%#: %#", describe(), error );
        return string( resultBuilder.view() );
    }

    expected<void> AutomationStep::readPropertiesOf( void* pParams, const void* pDefaults, const TypeInfo& typeInfo ) const
    {
        // 속성은 파일을 읽을 때 글로 풀어 뒀다 — 원소 하나를 다시 지어 XML 칸 읽기(`XMLFields`)와 같은 규칙으로 읽는다.
        XMLDocument   document;
        const XMLNode node = document.appendRoot( _kind.c_str() );
        for ( const AutomationAttribute& attribute : _listAttribute )
        {
            node.appendAttribute( attribute._name.c_str(), string_view{ attribute._value } );
        }
        // 단계 위치는 `describeError` 가 붙이므로 결과 글 앞에 짧은 출처 이름만 단다.
        ValidationContext issues;
        if ( XMLFields::readProperties( node, pParams, pDefaults, typeInfo, issues ) )
            return {};
        // 첫 오류만 — 뒤 오류는 대개 첫 오류의 결과다.
        Error error{ ErrorKind::InvalidArgument, "attributes do not fit the step" };
        if ( issues.getIssues().empty() == false )
            error.appendDetail( "attributes: " ).appendDetail( issues.getIssues().front()._message );
        return unexpected( error );
    }

    expected<void> AutomationStep::validateAllowedAttributes( std::initializer_list<string_view> listAllowed ) const
    {
        for ( const AutomationAttribute& attribute : _listAttribute )
        {
            bool bKnown = false;
            for ( const string_view allowed : listAllowed )
            {
                bKnown = bKnown || string_view{ attribute._name } == allowed;
            }
            if ( bKnown == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "unknown attribute", attribute._name } );
        }
        return {};
    }

    expected<void> AutomationStep::validateRequiredAttributes( std::initializer_list<string_view> listAllowed, std::initializer_list<string_view> listRequired ) const
    {
        const expected<void> allowed = validateAllowedAttributes( listAllowed );
        if ( allowed.has_value() == false )
            return allowed;
        for ( const string_view required : listRequired )
        {
            if ( findAttribute( required ) == nullptr )
                return unexpected( Error{ ErrorKind::NotFound, "needs the attribute", required } );
        }
        return {};
    }

    expected<const string*> AutomationStep::requireAttribute( string_view name ) const
    {
        const string* pValue = findAttribute( name );
        if ( pValue == nullptr )
            return unexpected( Error{ ErrorKind::NotFound, "needs the attribute", name } );
        return pValue;
    }

    AutomationScenario::AutomationScenario()
        : _listStep{}
        , _listAdvanceSpan{}
        , _testParams{}
        , _name{}
        , _sourcePath{}
        , _fixedDelta{ constant::time::kDefaultFixedStepSeconds }
        , _wallTimeout{ AutomationTimeLimits::kDefaultWallTimeout }
        , _timeoutFrames{ AutomationScenarioInternal::kDefaultTimeoutFrames }
        , _startTimeoutFrames{ AutomationScenarioInternal::kDefaultStartTimeoutFrames }
        , _startCondition{ AutomationStartCondition::ScenePlaying }
        , _inputMode{ VirtualInputMode::Exclusive }
        , _bFixedDeltaDeclared{ SW_FALSE }
        , _bRealTime{ SW_FALSE }
        , _reservedScenario{ 0 }
    {
    }

    bool AutomationScenario::isAdvanceSimulationFrame( uint32 frameIndex ) const
    {
        for ( const AdvanceSpan& span : _listAdvanceSpan )
        {
            if ( span._firstFrame <= frameIndex && frameIndex < span._firstFrame + span._frameCount )
                return true;
        }
        return false;
    }

    uint32 AutomationScenario::findAdvanceSimulationFramesStartingAt( uint32 frameIndex ) const
    {
        for ( const AdvanceSpan& span : _listAdvanceSpan )
        {
            if ( span._firstFrame == frameIndex )
                return span._frameCount;
        }
        return 0;
    }

    bool AutomationScenario::hasFrameStartJobAt( size_t firstStepIndex, uint32 frameIndex ) const
    {
        if ( findAdvanceSimulationFramesStartingAt( frameIndex ) > 0 )
            return true;
        for ( size_t stepIndex = firstStepIndex; stepIndex < _listStep.size() && _listStep[stepIndex]._frameIndex <= frameIndex; ++stepIndex )
        {
            const AutomationStepRegistration* pRegistration = AutomationStepRegistry::find( _listStep[stepIndex]._kind );
            // 읽기(`parseSteps`)가 프레임 처음 단계를 가르는 것과 같은 모양이다 — 실행 함수가 없는 입력 단계와 입력 전 단계. 기다리기만 하는 단계는 빼다.
            const bool bRunsAtFrameStart = pRegistration != nullptr && pRegistration->isWaitOnly() == false && ( pRegistration->_pRun == nullptr || pRegistration->_bBeforeInput );
            if ( _listStep[stepIndex]._frameIndex == frameIndex && bRunsAtFrameStart )
                return true;
        }
        return false;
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
            for ( AutomationAttribute& attribute : step._listAttribute )
            {
                attribute._value = StringUtil::replace( attribute._value, kAutomationOutputToken, outputFolder );
            }
        }
    }

    expected<void> AutomationScenario::loadFromPath( const AssetID& assetID )
    {
        const string_view path = assetID.view();
        XMLDocument       doc;
        if ( doc.loadAsset( assetID ) == false )
        {
            // 단계를 가른다 — 읽기(`[read]`, 에셋 ID 가 안 풀린다)와 XML 문법(`[xml]`)은 고치는 곳이 다르다. 형식 검사(`parse`)의 오류는 그 문장이 말한다.
            if ( AssetIO::hasAsset( assetID ) )
                return unexpected( Error{ ErrorKind::InvalidArgument, "[xml] the scenario is not well-formed XML", doc.getLastError() } );
            return unexpected( Error{ ErrorKind::NotFound, "[read] the scenario file was not found", AutomationScenarioInternal::describeReadFailure( path ) } );
        }
        return parse( doc.saveToString(), path );
    }

    expected<void> AutomationScenario::parseRootAttribute( string_view name, const utf8* pText )
    {
        using Internal = AutomationScenarioInternal;
        if ( name == "name" )
        {
            _name = pText;
            return {};
        }
        if ( name == "fixedDelta" )
        {
            const bool bOk = DevCommandRegistrySubsystem::readPositiveFloatArgument( string_view{ pText }, _fixedDelta );
            if ( bOk == false )
                return unexpected( Internal::makeValueError( "must be a positive number", name, pText ) );
            _bFixedDeltaDeclared = SW_TRUE;
            return {};
        }
        if ( name == "realTime" )
        {
            const expected<bool> read = Internal::readBool( "realTime", pText );
            if ( read.has_value() == false )
                return unexpected( read.error() );
            _bRealTime = *read ? SW_TRUE : SW_FALSE;
            return {};
        }
        if ( name == "timeoutFrames" || name == "startTimeoutFrames" )
        {
            uint32&                target = name == "timeoutFrames" ? _timeoutFrames : _startTimeoutFrames;
            const expected<uint32> read   = Internal::readUint( pText, name == "timeoutFrames" ? "timeoutFrames" : "startTimeoutFrames" );
            if ( read.has_value() == false )
                return unexpected( read.error() );
            target = *read;
            return {};
        }
        if ( name == "wallTimeoutSeconds" )
        {
            // 0 이나 음수로 상한을 끄지 못한다 — 끝나지 않는 시나리오가 테스트의 프로세스 시한(보고 없는 kill)까지 가는 것이 이 값이 막는 결함이다.
            // 상한은 시계 보류 시한(`AutomationTimeLimits`)보다 짧아야 한다 — 그 이상이면 프로세스 시한이 먼저 죽여 보고가 없다. 모든 시나리오 파일을 읽는 데이터 테스트가 이 자리에서 잡는다.
            float32    seconds = 0.0f;
            Duration   timeout{};
            const bool bParsed  = StringUtil::parseFloat( string_view{ pText }, seconds ) && Duration::fromKeyUnit( seconds, constant::time::kNanosecondsPerSecond, timeout );
            const bool bInRange = bParsed && Duration::zero() < timeout && timeout < AutomationTimeLimits::kClockHoldTimeout;
            if ( bInRange == false )
                return unexpected( Internal::makeValueError( "must be a positive number of seconds below the clock-hold timeout (AutomationTimeLimits::kClockHoldTimeout)", name, pText ) );
            _wallTimeout = timeout;
            return {};
        }
        if ( name == "startAfter" )
        {
            const string_view value = pText;
            if ( value == "ScenePlaying" )
                _startCondition = AutomationStartCondition::ScenePlaying;
            else if ( value == "Immediately" )
                _startCondition = AutomationStartCondition::Immediately;
            else
                return unexpected( Error{ ErrorKind::InvalidArgument, "unknown startAfter (ScenePlaying | Immediately)", value } );
            return {};
        }
        const bool bTestFlagAttribute = name == "requireForeground" || name == "editor" || name == "present" || name == "presentCapture";
        if ( bTestFlagAttribute )
        {
            bool&                target = name == "requireForeground" ? _testParams._bRequiresForeground
                                        : name == "editor"            ? _testParams._bRequiresEditor
                                        : name == "present"           ? _testParams._bPresents
                                                                      : _testParams._bKeepsPresentCapture;
            const expected<bool> read   = Internal::readBool( name == "requireForeground" ? "requireForeground"
                                                              : name == "editor"          ? "editor"
                                                              : name == "present"         ? "present"
                                                                                          : "presentCapture",
                                                            pText );
            if ( read.has_value() == false )
                return unexpected( read.error() );
            target = *read;
            return {};
        }
        if ( name == "needsModule" )
        {
            _testParams._listRequiredModule.clear();
            for ( const string_view moduleName : StringUtil::split( pText, ",", StringSplitParams{ true, true } ) )
            {
                _testParams._listRequiredModule.emplace_back( moduleName );
            }
            if ( _testParams._listRequiredModule.empty() )
                return unexpected( Error{ ErrorKind::InvalidArgument, "needsModule needs at least one module name (comma separated)" } );
            return {};
        }
        if ( name == "input" )
        {
            const string_view value = pText;
            if ( value == "exclusive" )
                _inputMode = VirtualInputMode::Exclusive;
            else if ( value == "mixed" )
                _inputMode = VirtualInputMode::Mixed;
            else
                return unexpected( Error{ ErrorKind::InvalidArgument, "unknown input mode (exclusive | mixed)", value } );
            return {};
        }
        return unexpected( Error{ ErrorKind::InvalidArgument, "unknown <Scenario> attribute", name } );
    }

    expected<void> AutomationScenario::parseStepNode( const XMLNode& stepNode, uint32 frameIndex, uint32& inoutOrderInFile )
    {
        const string_view kind = stepNode.getName();
        if ( kind.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "<Scenario> holds text - only step elements may sit there", _sourcePath } );
        if ( stepNode.findChild().isValid() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a step has child elements - steps are flat, written in the order they run", kind } );
        AutomationStep step{};
        step._kind        = string( kind );
        step._frameIndex  = frameIndex;
        step._orderInFile = inoutOrderInFile++;
        for ( XMLAttribute attribute = stepNode.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            AutomationAttribute value{};
            value._name  = attribute.getName();
            value._value = attribute.getValue();
            step._listAttribute.push_back( std::move( value ) );
        }
        _listStep.push_back( std::move( step ) );
        return {};
    }

    expected<void> AutomationScenario::parseChildren( const XMLNode& root )
    {
        using Internal           = AutomationScenarioInternal;
        uint32 orderInFile       = 0;
        uint32 frameCursor       = 0;     ///< 지금까지 `<AdvanceSimulation>` 이 흘린 프레임 — 단계는 적은 순서대로 이 프레임에 돈다
        bool   bCursorFrameUsed  = false; ///< 지금 프레임에 이미 단계가 있다
        bool   bFrameEndAtCursor = false; ///< 지금 프레임에 틱 뒤 단계(판정 · 사진)가 이미 있다
        for ( XMLNode atNode = root.findChild(); atNode.isValid(); atNode = atNode.findNextSibling() )
        {
            const string_view elementName = atNode.getName();
            if ( atNode.isNamed( "Load" ) )
            {
                if ( _testParams._load._bDeclared )
                    return unexpected( Error{ ErrorKind::AlreadyExists, "only one <Load> may sit under <Scenario>", _sourcePath } );
                expected<void> loaded = parseLoad( atNode );
                if ( loaded.has_value() == false )
                    return loaded;
                continue;
            }
            if ( atNode.isNamed( "Scratch" ) )
            {
                // 칸은 리플렉션 구조체가 정한다 — 원본 폴더는 경로 칸(`DataPath`)이라 참조 검사 · 옮기기가 따라간다.
                auto [params, bParamsRead] = XMLFields::readPropertiesAndReport<AutomationScratchParams>( atNode, _sourcePath );
                if ( bParamsRead == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "<Scratch> needs from=\"<source folder>\" and as=\"<scratch domain>/<folder>\"", _sourcePath } );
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
                const string_view id     = atNode.getAttributeText( "id" );
                const string_view reason = atNode.getAttributeText( "reason" );
                const bool        bValid = id.empty() == false && reason.empty() == false && id.find_first_of( "*?" ) == string_view::npos &&
                                    atNode.getFirstAttribute().isValid() && atNode.getFirstAttribute().getNext().isValid() &&
                                    atNode.getFirstAttribute().getNext().getNext().isValid() == false;
                if ( bValid == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "<AllowLog> needs exactly id=\"<log id>\" and reason=\"<why it is allowed>\" (no wildcard)", id } );
                _testParams._listAllowedLog.push_back( AutomationAttribute{ string( id ), string( reason ) } );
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
                return unexpected( Error{ ErrorKind::Unsupported,
                                          "<At frame> is gone - write the steps in the order they run and put <WaitUntil> where something must finish and <AdvanceSimulation frames=\"N\"/> where simulated time itself is the test",
                                          _sourcePath } );
            }
            if ( atNode.isNamed( "Wait" ) )
            {
                return unexpected( Error{ ErrorKind::Unsupported,
                                          "<Wait> is gone - put <WaitUntil> where something must finish, <AdvanceSimulation frames=\"N\"/> where simulated time itself is the test "
                                          "and <AdvanceSimulation frames=\"N\" render=\"true\"/> where every drawn frame is the test (frame time · load windows)",
                                          _sourcePath } );
            }
            if ( atNode.isNamed( "AdvanceSimulation" ) )
            {
                const expected<Internal::AdvanceRead> advance = Internal::readAdvanceSimulation( atNode, _bFixedDeltaDeclared == SW_TRUE && _bRealTime == SW_FALSE );
                if ( advance.has_value() == false )
                    return unexpected( advance.error() );
                // 진행 구간은 앞 단계가 돈 프레임 뒤부터 다음 단계가 도는 프레임 앞까지다 — 단계가 도는 프레임(판정 · 사진)은 늘 보통 프레임이다.
                // 모두 그리는 진행(`render="true"`)은 구간을 두지 않는다 — 그 프레임은 보통 프레임이다.
                const uint32           firstFrame = bCursorFrameUsed ? frameCursor + 1u : frameCursor;
                const expected<uint32> endFrame   = Internal::advanceCursor( frameCursor, advance->_frames ); // 다음 단계의 프레임(빼고)
                if ( endFrame.has_value() == false )
                    return unexpected( endFrame.error() );
                if ( advance->_bRender == false && *endFrame > firstFrame )
                    _listAdvanceSpan.push_back( AdvanceSpan{ firstFrame, *endFrame - firstFrame } );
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
            const bool bRunsAtFrameStart  = pRegistration != nullptr && bWaitUntil == false && ( pRegistration->_pRun == nullptr || pRegistration->_bBeforeInput );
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
            expected<void> parsed = parseStepNode( atNode, frameCursor, orderInFile );
            if ( parsed.has_value() == false )
                return parsed;
            bCursorFrameUsed  = true;
            bFrameEndAtCursor = bFrameEndAtCursor || ( pRegistration != nullptr && bWaitUntil == false && bRunsAtFrameStart == false );
            // `<Tap hold="N">`(누르는 길이를 받는 단계, `_bPressDuration`)은 누른 프레임부터 N 프레임 뒤에 뗀다 — 뒤 단계를 떼는 프레임으로 넘긴다. 안 넘기면 뒤 단계가
            // 누르는 동안에 돌고, 같은 슬롯의 다음 `<Tap>` 은 아직 눌린 키를 다시 눌러 새 누름이 되지 않았다(일시정지 메뉴의 둘째 Esc 가 닫지 못함 — cutscenetrigger). hold 1 은 지금처럼 다음 프레임에 뗀다.
            if ( pRegistration != nullptr && pRegistration->_bPressDuration )
            {
                const string_view holdText  = atNode.getAttributeText( "hold" );
                int32             hold      = 1;
                const bool        bLongHold = holdText.empty() == false && StringUtil::parseInt( holdText, hold ) && hold > 1;
                if ( bLongHold )
                {
                    // 떼는 프레임(+hold)의 다음 — 같은 프레임의 떼기 · 누르기는 장치가 눌린 채로 끝난다
                    const expected<uint32> releasedFrame = Internal::advanceCursor( frameCursor, static_cast<uint64>( hold ) + 1u );
                    if ( releasedFrame.has_value() == false )
                        return unexpected( releasedFrame.error() );
                    frameCursor       = *releasedFrame;
                    bCursorFrameUsed  = false;
                    bFrameEndAtCursor = false;
                }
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
        return {};
    }

    expected<void> AutomationScenario::parse( string_view xmlText, string_view sourceName )
    {
        expected<void> result{};
        if ( StagedRead::into( *this, [&]( AutomationScenario& staged )
        {
            result = staged.parseDocument( xmlText, sourceName );
            return result.has_value();
        } ) == false )
            return result;
        return {};
    }

    expected<void> AutomationScenario::parseDocument( string_view xmlText, string_view sourceName )
    {
        _sourcePath = sourceName.empty() ? string( "<memory>" ) : string( sourceName );

        XMLDocument doc;
        if ( doc.parse( xmlText, sourceName ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "[xml] the scenario is not well-formed XML", doc.getLastError() } );
        const XMLNode root = doc.getRoot( nullptr );
        if ( root.isValid() == false || root.isNamed( "Scenario" ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the root element must be <Scenario>", _sourcePath } );

        // 루트 속성: 모르는 속성은 읽기 오류다(오타가 기본값으로 조용히 바뀌지 않게 한다).
        for ( XMLAttribute attribute = root.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            expected<void> read = parseRootAttribute( attribute.getName(), attribute.getValue() );
            if ( read.has_value() == false )
                return read;
        }
        if ( _name.empty() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "<Scenario> needs a name", _sourcePath } );

        expected<void> children = parseChildren( root );
        if ( children.has_value() == false )
            return children;
        // 프레임 순이다(같은 프레임은 파일 순이며 안정 정렬이다).
        VectorUtil::sort<SortStability::Stable>( _listStep, []( const AutomationStep& lhs, const AutomationStep& rhs )
        {
            return lhs._frameIndex < rhs._frameIndex;
        } );
        // 부하 시나리오는 측정 창이 끝낸다 — `<Pass/>` 가 있으면 창이 닫히기 전에 프로세스가 끝나 보고가 없다.
        for ( const AutomationStep& step : _listStep )
        {
            for ( const AutomationAttribute& attribute : step._listAttribute )
            {
                if ( attribute._value.find( kAutomationOutputFolder ) != string::npos ) // 시나리오 글 안의 직접 표기를 찾는다(폴더 자신도 직접 표기다)
                {
                    return unexpected( Error{ ErrorKind::InvalidArgument,
                                              "write the run's output folder as {out} (kAutomationOutputToken) - a literal path has no process suffix, so runs side by side (one per backend) "
                                              "overwrite each other's files",
                                              step.describe() } );
                }
            }
            const AutomationStepRegistration* pRegistration = _testParams._load._bDeclared ? AutomationStepRegistry::find( step._kind ) : nullptr;
            if ( pRegistration != nullptr && pRegistration->_bEndsWithPass )
                return unexpected( Error{ ErrorKind::InvalidArgument, "a scenario with <Load> ends when its measurement window closes - remove <Pass/>", step.describe() } );
        }
        // 프레임 시한은 적은 프레임(고정 대기 · 단계)만 센다 — 붙잡는 대기는 저마다 제 시한이 있다. 그래서 마지막 단계가 시한 밖이면 실행 전에 늘 지는 파일이다.
        const bool bLastStepPastTimeout = _testParams._load._bDeclared == false && _listStep.empty() == false && _listStep.back()._frameIndex > _timeoutFrames;
        if ( bLastStepPastTimeout )
        {
            utf8 arrFrames[constant::buffer::kMax64]{};
            formatTruncated( arrFrames, constant::buffer::kMax64, " at frame %#, timeoutFrames %#", _listStep.back()._frameIndex, _timeoutFrames );
            return unexpected( Error{ ErrorKind::InvalidArgument, "the last step is past timeoutFrames (the limit counts written frames - fixed waits and steps; each held wait keeps its own limit)",
                                      _listStep.back().describe() }
                                   .appendDetail( arrFrames ) );
        }
        return {};
    }

    string AutomationTestParams::makeLaunchArguments() const
    {
        StringBuilder<constant::buffer::kMax256> arguments;
        for ( const AutomationAttribute& variable : _listLaunchVariable )
        {
            arguments.appendFormat( "%#%#=%#", arguments.size() == 0 ? "-" : " -", variable._name, variable._value );
        }
        return string( arguments.view() );
    }

    expected<void> AutomationScenario::parseLoad( const XMLNode& node )
    {
        using Internal               = AutomationScenarioInternal;
        _testParams._load._bDeclared = true;
        for ( XMLAttribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            const string_view name  = attribute.getName();
            const utf8*       pText = attribute.getValue();
            if ( name == "clients" )
            {
                const expected<uint32> read = Internal::readUint( pText, "clients" );
                if ( read.has_value() == false )
                    return unexpected( read.error() );
                _testParams._load._clientCount = *read;
            }
            else if ( name == "meshes" )
            {
                const expected<uint32> read = Internal::readUint( pText, "meshes" );
                if ( read.has_value() == false )
                    return unexpected( read.error() );
                _testParams._load._meshCount = *read;
            }
            else if ( name == "movers" )
            {
                const expected<uint32> read = Internal::readUint( pText, "movers" );
                if ( read.has_value() == false )
                    return unexpected( read.error() );
                _testParams._load._moverCount = *read;
            }
            else if ( name == "duration" || name == "rampUp" )
            {
                Duration& outTime = name == "duration" ? _testParams._load._duration : _testParams._load._rampUp;
                float32   number  = 0.0f;
                if ( DevCommandRegistrySubsystem::readFloatArgument( string_view{ pText }, 0.0f, MathUtil::kMaxFloat, number ) == false ||
                     Duration::fromKeyUnit( number, constant::time::kNanosecondsPerSecond, outTime ) == false )
                    return unexpected( Internal::makeValueError( "<Load> needs a non-negative number", name, pText ) );
            }
            else if ( name == "network" )
            {
                NetEmulationPresetTable presetTable;
                const DataPath&         presetPath = engine::getSubsystem<EngineDefaultAssets>()._netEmulationPresets;
                if ( presetTable.loadFromAsset( AssetID{ presetPath.get() } ) == false )
                    return unexpected( Error{ ErrorKind::NotFound, "<Load network> presets could not be read", presetPath.get() } );
                if ( presetTable.findPreset( pText ) == nullptr )
                    return unexpected( Error{ ErrorKind::NotFound, "<Load> names an unknown network preset", pText }.appendDetail( " (" ).appendDetail( presetTable.makePresetNames() ).appendDetail( ")" ) );
                _testParams._load._network = pText;
            }
            else
            {
                return unexpected( Error{ ErrorKind::InvalidArgument, "<Load> has an unknown attribute", name } );
            }
        }
        if ( _testParams._load._duration <= Duration::zero() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "<Load> needs duration > 0 (the measurement window)" } );
        return {};
    }
} // namespace sw
