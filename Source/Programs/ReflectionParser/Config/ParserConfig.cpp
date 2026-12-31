#include "pch.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Process/Process.h"
#include "Core/Serialization/ReadLimits.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include <nlohmann/json.hpp>

namespace sw
{
    namespace
    {
        /** @brief ParserConfig.json 의 섹션 · 키입니다. */
        namespace jsonkey
        {
            constexpr const utf8* kParserArgsSection  = "parser_args";
            constexpr const utf8* kArgsDefault        = "default";
            constexpr const utf8* kArgsExtra          = "extra";
            constexpr const utf8* kArgsForceInclude   = "force_include";
            constexpr const utf8* kParsing            = "parsing";
            constexpr const utf8* kTuning             = "tuning";
            constexpr const utf8* kTargetOptionMap    = "target_options";
            constexpr const utf8* kTargetOptionPass   = "target_option_pass_prefixes";
            constexpr const utf8* kTargetOptionIgnore = "target_option_ignored_prefixes";

            // parsing.*
            constexpr const utf8* kParsingComponentBaseTypes         = "component_base_types";
            constexpr const utf8* kParsingSubsystemBaseTypes         = "subsystem_base_types";
            constexpr const utf8* kParsingDevEntryExtensionBaseTypes = "dev_entry_extension_base_types";
            constexpr const utf8* kParsingTypeStripPrefixes          = "type_strip_prefixes";
            constexpr const utf8* kParsingCheckSkipPaths             = "check_skip_paths";
            constexpr const utf8* kParsingDevStateExemptPaths        = "dev_state_exempt_paths";

            // tuning.*
            constexpr const utf8* kMaxParallelParses         = "max_parallel_parses";
            constexpr const utf8* kMinTranslationUnitsForPCH = "min_translation_units_for_pch";
        } // namespace jsonkey

        /** @brief 플래그 값이 들어갈 멤버입니다. 글 하나 · 글 목록 · 디스크 경로 하나 · 디스크 경로 목록 중 정확히 하나다(형식이 막는다). */
        using OptionTarget = std::variant<string ParserParams::*, vector<string> ParserParams::*, AbsolutePath ParserParams::*, vector<AbsolutePath> ParserParams::*>;

        /** @brief 플래그 한 줄입니다. */
        struct OptionRow
        {
            const utf8*  _pFlag{ nullptr };
            OptionTarget _target;
            const utf8*  _pValueName{ nullptr };
            const utf8*  _pHelp{ nullptr };
        };

        constexpr OptionRow kArrOptionRow[] = {
            {          cli::kInput,       &ParserParams::_listInputFile,              "<header.h>",                                                                      "header or .cpp to parse (repeatable)"},
            {         cli::kOutput,           &ParserParams::_outputDir,                   "<dir>",                                         "directory for .gen.cpp / .gen.meta.cpp / .gen.inl / FlagOps.gen.h"},
            {   cli::kIntermediate,     &ParserParams::_intermediateDir,                   "<dir>",                                                      "directory for stamps and target lists (not compiled)"},
            {        cli::kInclude,     &ParserParams::_listIncludePath,                   "<dir>",                                                                           "clang include path (repeatable)"},
            {         cli::kConfig,          &ParserParams::_configPath, "<abs ParserConfig.json>",                                                            "committed Config/Environment/ParserConfig.json"},
            {         cli::kModule,          &ParserParams::_moduleName,                  "<name>",                                       "runtime module the types register under (the CMake target's module)"},
            {cli::kEmitBuiltinsGen, &ParserParams::_emitBuiltinsGenPath,              "<file.cpp>",                                                               "only write ReflectBuiltins.gen.cpp and exit"},
            { cli::kTargetArgument,  &ParserParams::_listTargetArgument,             "<clang arg>", "clang argument describing the build target: -D target macro, --target=, --sysroot=, -isystem (repeatable)"},
            {   cli::kTargetOption,      &ParserParams::_listTargetFlag,        "<compile option>",      "the target's compile option as CMake has it; target_options maps it to a clang argument (repeatable)"},
            {        cli::kDepfile,         &ParserParams::_depfilePath,                "<file.d>",                                          "write the headers the inputs include as a Makefile-style depfile"},
            {      cli::kSharedPCH,       &ParserParams::_sharedPCHPath,              "<file.pch>",    "PCH another step baked with --bake-pch; every translation unit reads it instead of parsing pch.h again"},
        };

        /** @brief 멤버 형식을 CommandLine 이 저장하는 견본 형식으로 바꿉니다(디스크 경로는 기동 폴더 기준으로 푸는 `CommandLineDiskPath`). */
        template <typename TMember>
        struct OptionSample
        {
            using Type = TMember;
        };
        template <>
        struct OptionSample<AbsolutePath>
        {
            using Type = CommandLineDiskPath;
        };
        template <>
        struct OptionSample<vector<AbsolutePath>>
        {
            using Type = vector<CommandLineDiskPath>;
        };

        /** @brief 줄 하나의 인자를 멤버 형식의 견본으로 등록합니다(`std::visit`). */
        struct OptionRegisterVisitor
        {
            CommandLine& _commandLine;
            string_view  _name;

            template <typename TMember>
            void operator()( TMember ParserParams::* ) const
            {
                _commandLine.addArgument( { _name }, typename OptionSample<TMember>::Type{}, CommandLineValueForm::JoinedOrSeparate );
            }
        };

        /** @brief 줄 하나의 파싱한 값을 멤버로 옮깁니다(`std::visit`). 적지 않은 인자는 멤버를 건드리지 않는다. */
        struct OptionReadVisitor
        {
            const CommandLine& _commandLine;
            ParserParams&      _params;
            string_view        _name;

            template <typename TMember>
            void operator()( TMember ParserParams::* pMember ) const
            {
                _commandLine.overrideIfGiven( _name, _params.*pMember );
            }
        };

        /** @brief 값 없이 켜는 플래그 한 줄입니다. */
        struct SwitchRow
        {
            const utf8* _pFlag;
            bool ParserParams::* _pSwitch;
            const utf8*          _pHelp;
        };

        constexpr SwitchRow kArrSwitchRow[] = {
            {       cli::kDump,        &ParserParams::_bDump,                                             "re-parse even up-to-date inputs and print what was extracted per header"},
            {cli::kModuleLocal, &ParserParams::_bModuleLocal,  "the target's types never cross a module boundary (executable, game module), so bus body types need no export macro"},
            {    cli::kFlagOps,     &ParserParams::_bFlagOps,              "write FlagOps.gen.h (the target may declare ENUM(Flags); without this switch such an enum is an error)"},
            {cli::kBelowEngine, &ParserParams::_bBelowEngine,                                   "Engine 아래 층 타깃이다. 생성 코드가 Engine 헤더와 고정 배치 스키마를 쓰지 않는다"},
            {    cli::kBakePCH,     &ParserParams::_bBakePCH, "only bake pch.h into ReflectionParser.pch in the --output directory (no --input); targets read it with --shared-pch"},
            {       cli::kHelp,        &ParserParams::_bHelp,                                                                                           "print this usage and exit"},
            {             "-h",        &ParserParams::_bHelp,                                                                                                      "same as --help"},
        };

        struct ParserConfigInternal
        {
            // clang 드라이버 문법이라 설정이 아니다(libclang 이 바뀌어도 같다).
            static constexpr const utf8* kIncludePrefix = "-I";
            static constexpr const utf8* kForceInclude  = "-include";
            static constexpr const utf8* kResourceDir   = "-resource-dir";

            /** @brief 헤더 경로(구분자는 두 OS 것 모두)가 @p listPart 의 조각(`/Test/Unit/` 처럼 앞뒤 `/` 를 붙여 폴더 경계를 적는다) 하나를 가졌는지 봅니다. */
            static bool hasAnyPathPart( const string_view headerPath, const vector<string>& listPart )
            {
                string path( headerPath );
                StringUtil::replaceChar( path, '\\', '/' );
                for ( const string& part : listPart )
                {
                    if ( path.find( part ) != string::npos )
                        return true;
                }
                return false;
            }

            /**
             * @brief 설정 파일을 JSON 으로 읽고, 읽었으면 경로를 남깁니다.
             * @return 선택 파일이 없거나 비었으면 null 객체와 true, 필수 파일(`Requirement::Required`)이 없거나 있는데 못 읽거나 JSON 이 깨졌거나 문서 상한(`ReadLimits::forDocument`)을 넘으면 false 입니다.
             * @details 깨진 설정을 기본값으로 대신하지 않는다 — 어느 칸이 왜 무시됐는지 남지 않고 libclang 오류가 엉뚱한 자리에서 난다.
             */
            [[nodiscard]] static bool loadDocument( const AbsolutePath& path, vector<AbsolutePath>& inoutListLoadedFile, nlohmann::json& outDocument, Requirement requirement )
            {
                outDocument         = nlohmann::json{};
                const bool bPresent = FileUtil::isRegularFile( path );
                if ( bPresent == false && requirement == Requirement::Required )
                {
                    SW_LOG_ERROR_ID( "ParserConfig.ParserSettingFileMissing", "Parser setting file '%#' is missing - it is committed and required", path.str() );
                    return false;
                }
                if ( bPresent == false )
                    return true;

                string text;
                if ( FileUtil::readTextFile( path, text ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "ParserConfig.ParserSettingFileExists", "Parser setting file '%#' exists but cannot be read", path.str() );
                    return false;
                }
                inoutListLoadedFile.push_back( path );
                if ( text.empty() )
                    return true;
                // 엔진 문서 입구(`JSONDocument`)와 같은 상한이다. 파서가 값을 짓기 전에 바이트를, 짓는 동안 값 수 · 깊이를 본다.
                constexpr ReadLimits                    kLimits    = ReadLimits::forDocument();
                uint64                                  valueCount = 0;
                bool                                    bTooLarge  = kLimits.allowsByteCount( text.size() ) == false;
                const nlohmann::json::parser_callback_t callback   = [&valueCount, &bTooLarge, kLimits]( int depth, nlohmann::json::parse_event_t event, nlohmann::json& ) -> bool
                {
                    const bool bValue = event == nlohmann::json::parse_event_t::object_start || event == nlohmann::json::parse_event_t::array_start ||
                                        event == nlohmann::json::parse_event_t::value;
                    if ( bValue )
                        ++valueCount;
                    bTooLarge = bTooLarge || kLimits.allowsCounted( valueCount ) == false || kLimits.allowsDepth( static_cast<uint32>( depth ) ) == false;
                    return bTooLarge == false; // 넘은 뒤의 값은 짓지 않는다(메모리를 더 쓰지 않게)
                };
                if ( bTooLarge == false )
                {
                    try
                    {
                        outDocument = nlohmann::json::parse( text, callback );
                    }
                    catch ( const nlohmann::json::parse_error& exception )
                    {
                        SW_LOG_ERROR_ID( "ParserConfig.ParserSettingFileNot", "Parser setting file '%#' is not valid JSON: %#", path.str(), exception.what() );
                        return false;
                    }
                }
                if ( bTooLarge )
                {
                    SW_LOG_ERROR_ID( "ParserConfig.ParserSettingFileTooLarge", "파서 설정 파일 '%#' 이 문서 상한(%# 바이트 · 값 %# 개 · 깊이 %#)을 넘는다", path.str(), ReadLimits::kMaxDocumentByteCount,
                                     ReadLimits::kMaxDocumentNodeCount, ReadLimits::kMaxDocumentDepth );
                    return false;
                }
                return true;
            }

            static void appendUnique( vector<string>& inoutListDestination, const vector<string>& listSource )
            {
                for ( const string& item : listSource )
                {
                    VectorUtil::addUnique( inoutListDestination, item );
                }
            }

            /** @brief 키가 있고 부호 없는 수면 값을 바꿉니다(없으면 앞 문서에서 읽은 값을 둔다. 필수 값의 누락은 `hasRequiredValues` 가 오류로 멈춘다). */
            static void assignUintIfPresent( uint32& outValue, const nlohmann::json& jsonSection, const utf8* pKey )
            {
                const auto it = jsonSection.find( pKey );
                if ( it != jsonSection.end() && it->is_number_unsigned() )
                    outValue = it->get<uint32>();
            }

            /** @brief JSON 배열 항목들을 string 벡터로 변환합니다. */
            static vector<string> collectStringArray( const nlohmann::json& arr )
            {
                vector<string> listResult;
                if ( arr.is_array() == false )
                    return listResult;
                for ( const nlohmann::json& item : arr )
                {
                    if ( item.is_string() )
                        listResult.push_back( item.get_ref<const std::string&>().c_str() );
                }
                return listResult;
            }

            /** @brief 키가 있고 배열이면 목록을 통째로 바꿉니다. */
            static void assignArrayIfPresent( vector<string>& outListValue, const nlohmann::json& jsonSection, const utf8* pKey )
            {
                const auto it = jsonSection.find( pKey );
                if ( it != jsonSection.end() && it->is_array() )
                    outListValue = collectStringArray( *it );
            }

            /** @brief 설정 목록 칸 하나입니다. `_bRequired` 면 빈 목록이 오류다(`hasRequiredValues` 가 같은 표를 본다). */
            struct ListBinding
            {
                vector<string> ParserConfig::* _member{ nullptr };
                bool                           _bRequired{ false };
                const utf8*                    _pKey{ nullptr };
            };

            static constexpr ListBinding kArrParsingBinding[] = {
                {        &ParserConfig::_listComponentBaseType,  true,         jsonkey::kParsingComponentBaseTypes},
                {        &ParserConfig::_listSubsystemBaseType,  true,         jsonkey::kParsingSubsystemBaseTypes},
                {&ParserConfig::_listDevEntryExtensionBaseType,  true, jsonkey::kParsingDevEntryExtensionBaseTypes},
                {          &ParserConfig::_listTypeStripPrefix,  true,          jsonkey::kParsingTypeStripPrefixes},
                {            &ParserConfig::_listCheckSkipPath, false,             jsonkey::kParsingCheckSkipPaths},
                {       &ParserConfig::_listDevStateExemptPath,  true,        jsonkey::kParsingDevStateExemptPaths},
            };

            static void applyParsingSection( ParserConfig& config, const nlohmann::json& jsonSection )
            {
                for ( const ListBinding& binding : kArrParsingBinding )
                {
                    assignArrayIfPresent( config.*binding._member, jsonSection, binding._pKey );
                }
            }

            static void applyTuningSection( ParserConfig& config, const nlohmann::json& jsonSection )
            {
                assignUintIfPresent( config._maxParallelParses, jsonSection, jsonkey::kMaxParallelParses );
                assignUintIfPresent( config._minTranslationUnitsForPCH, jsonSection, jsonkey::kMinTranslationUnitsForPCH );
            }

            /**
             * @brief 커밋된 설정이 채워야 하는 값이 모두 있는지 봅니다. 빠진 것마다 키를 알리고 false 입니다.
             * @details 필수 설정을 코드 기본값으로 대신하지 않는다. 누락된 항목은 경고와 함께 실패 처리한다.
             */
            [[nodiscard]] static bool hasRequiredValues( const ParserConfig& config, const string& configPath )
            {
                bool bComplete = true;
                for ( const ListBinding& binding : kArrParsingBinding )
                {
                    if ( binding._bRequired == false || ( config.*binding._member ).empty() == false )
                        continue;
                    SW_LOG_ERROR_ID( "ParserConfig.RequiredNonEmptyList", "%#: '%#.%#' is required (a non-empty list)", configPath, jsonkey::kParsing, binding._pKey );
                    bComplete = false;
                }
                if ( config._maxParallelParses == 0 )
                {
                    SW_LOG_ERROR_ID( "ParserConfig.TuningMaxParallelParses", "%#: 'tuning.max_parallel_parses' is required (a positive number)", configPath );
                    bComplete = false;
                }
                if ( config._minTranslationUnitsForPCH < 2 )
                {
                    SW_LOG_ERROR_ID( "ParserConfig.TuningMinTranslationUnitsForPCH", "%#: 'tuning.min_translation_units_for_pch' is required (2 or more - one unit gains nothing from a PCH)",
                                     configPath );
                    bComplete = false;
                }
                return bComplete;
            }

            using ApplyFunction = void ( * )( ParserConfig&, const nlohmann::json& );

            /** @brief 설정 문서의 한 섹션을 적용합니다. */
            static void applyConfigSection( ParserConfig& config, const nlohmann::json& configDoc, const utf8* pSectionKey, ApplyFunction applyFn )
            {
                const auto itSection = configDoc.find( pSectionKey );
                if ( itSection != configDoc.end() && itSection->is_object() )
                    applyFn( config, *itSection );
            }

            static vector<string> loadArgsFromDocument( const nlohmann::json& doc )
            {
                vector<string> outList;
                const auto     itArgs = doc.find( jsonkey::kParserArgsSection );
                if ( itArgs == doc.end() || itArgs->is_object() == false )
                    return outList;

                const nlohmann::json& argsSection = *itArgs;
                appendUnique( outList, collectStringArray( argsSection.value( jsonkey::kArgsDefault, nlohmann::json{} ) ) );
                appendUnique( outList, collectStringArray( argsSection.value( jsonkey::kArgsExtra, nlohmann::json{} ) ) );
                return outList;
            }

            /** @brief @p text 가 @p arr(글 배열)의 접두어 하나로 시작하면 true 입니다. */
            static bool startsWithAnyPrefix( const string_view text, const nlohmann::json& arr )
            {
                for ( const string& prefix : collectStringArray( arr ) )
                {
                    if ( prefix.empty() == false && StringUtil::startsWith( text, prefix ) )
                        return true;
                }
                return false;
            }

            /**
             * @brief 타깃 컴파일 옵션을 libclang 인자로 바꿔 @p outListArgument 에 더합니다. 표 셋 중 하나에 있어야 한다 — 바꾸는 표(`target_options`: 옵션 → 인자),
             *        그대로 넘기는 접두어(`target_option_pass_prefixes`: `-march=` 같은 대상 기능), 파싱 뜻이 없어 버리는 접두어(`target_option_ignored_prefixes`: 경고 · 최적화 · `/FI`).
             * @details 어느 표에도 없는 옵션은 생성 오류다. 조용히 버리면 뜻 있는 옵션(매크로를 정의하거나 언어 규칙을 바꾸는 것)이 새로 생겨도 파서만 옛 규칙으로 읽는다.
             */
            [[nodiscard]] static bool appendTargetArgs( const nlohmann::json& configDoc, const string& configPath, const vector<string>& listTargetFlag, vector<string>& outListArgument )
            {
                const auto mapIt          = configDoc.find( jsonkey::kTargetOptionMap );
                const auto passIt         = configDoc.find( jsonkey::kTargetOptionPass );
                const auto ignoreIt       = configDoc.find( jsonkey::kTargetOptionIgnore );
                const bool bTablesMissing = mapIt == configDoc.end() || mapIt->is_object() == false || passIt == configDoc.end() || passIt->is_array() == false ||
                                            ignoreIt == configDoc.end() || ignoreIt->is_array() == false;
                if ( bTablesMissing )
                {
                    SW_LOG_ERROR_ID( "ParserConfig.NoTargetOptionMap", "ERROR: %#: parser config needs '%#' (object), '%#' and '%#' (arrays) for the target compile options", configPath, jsonkey::kTargetOptionMap,
                                     jsonkey::kTargetOptionPass, jsonkey::kTargetOptionIgnore );
                    return false;
                }
                bool bAllKnown = true;
                for ( const string& targetOption : listTargetFlag )
                {
                    const auto rowIt = mapIt->find( targetOption.c_str() );
                    if ( rowIt != mapIt->end() )
                    {
                        if ( rowIt->is_array() == false )
                        {
                            SW_LOG_ERROR_ID( "ParserConfig.BadTargetOptionRow", "ERROR: %#: '%#.%#' must be an array of clang arguments", configPath, jsonkey::kTargetOptionMap, targetOption );
                            return false;
                        }
                        for ( const string& argument : collectStringArray( *rowIt ) )
                        {
                            outListArgument.push_back( argument );
                        }
                        continue;
                    }
                    if ( startsWithAnyPrefix( targetOption, *passIt ) )
                    {
                        outListArgument.push_back( targetOption );
                        continue;
                    }
                    if ( startsWithAnyPrefix( targetOption, *ignoreIt ) )
                    {
                        SW_LOG_TRACE_ID( "ParserConfig.TargetOptionDropped", "Target compile option '%#' does not change parsing; dropped.", targetOption );
                        continue;
                    }
                    SW_LOG_ERROR_ID( "ParserConfig.UnknownTargetOption",
                                     "Target compile option '%#' is in none of %# / %# / %# (Config/Environment/ParserConfig.json) - say whether it changes parsing",
                                     targetOption, jsonkey::kTargetOptionMap, jsonkey::kTargetOptionPass, jsonkey::kTargetOptionIgnore );
                    bAllKnown = false;
                }
                return bAllKnown;
            }

            static vector<string> loadForceIncludeFromDocument( const nlohmann::json& doc )
            {
                const auto itArgs = doc.find( jsonkey::kParserArgsSection );
                if ( itArgs == doc.end() || itArgs->is_object() == false )
                    return {};
                return collectStringArray( itArgs->value( jsonkey::kArgsForceInclude, nlohmann::json{} ) );
            }

            /** @brief 표의 줄마다 인자 하나를 등록합니다. 값은 CMake 가 넘기는 꼴(`--input <파일>`)이라 다음 인자로도 받는다. */
            static void registerArguments( CommandLine& commandLine )
            {
                for ( const OptionRow& row : kArrOptionRow )
                {
                    std::visit( OptionRegisterVisitor{ commandLine, CommandLine::getArgumentName( row._pFlag ) }, row._target );
                }
                for ( const SwitchRow& row : kArrSwitchRow )
                {
                    commandLine.addArgument( { CommandLine::getArgumentName( row._pFlag ) }, false );
                }
            }

            /** @brief 파싱한 값을 표의 멤버로 옮깁니다. 적지 않은 인자는 멤버를 건드리지 않는다. */
            static void readArguments( const CommandLine& commandLine, ParserParams& outParams )
            {
                for ( const OptionRow& row : kArrOptionRow )
                {
                    std::visit( OptionReadVisitor{ commandLine, outParams, CommandLine::getArgumentName( row._pFlag ) }, row._target );
                }
                for ( const SwitchRow& row : kArrSwitchRow )
                {
                    if ( commandLine.isFlagGiven( CommandLine::getArgumentName( row._pFlag ) ) )
                        outParams.*row._pSwitch = true;
                }
            }

            /** @brief 비어 있으면 무엇이 빠졌는지 알리고 false 입니다. */
            static bool isGiven( string_view value, const utf8* pFlag, const utf8* pMode )
            {
                if ( value.empty() == false )
                    return true;
                SW_LOG_ERROR_ID( "ParserParams.Requires", "%# requires %#.", pMode, pFlag );
                return false;
            }
        };
    } // namespace

    ParserConfig::ParserConfig() noexcept
        : _listBaseArgument{}
        , _listForceInclude{}
        , _listComponentBaseType{}
        , _listSubsystemBaseType{}
        , _listDevEntryExtensionBaseType{}
        , _listTypeStripPrefix{}
        , _listCheckSkipPath{}
        , _listDevStateExemptPath{}
        , _listLoadedFile{}
        , _maxParallelParses{ 0 }
        , _minTranslationUnitsForPCH{ 0 }
    {
    }

    bool ParserConfig::load( const AbsolutePath& configPath, const vector<string>& listTargetArgument, const vector<string>& listTargetFlag )
    {
        return StagedRead::into( *this, [&]( ParserConfig& staged )
        { return staged.readDocument( configPath, listTargetArgument, listTargetFlag ); } );
    }

    bool ParserConfig::readDocument( const AbsolutePath& configPath, const vector<string>& listTargetArgument, const vector<string>& listTargetFlag )
    {
        if ( configPath.empty() )
        {
            SW_LOG_ERROR_ID( "ParserConfig.MustAbsolutePathGot", "%# must be an absolute path to %# (got '%#')", cli::kConfig, sw::config::kFileParserConfig, configPath.str() );
            return false;
        }
        nlohmann::json configDoc;
        if ( ParserConfigInternal::loadDocument( configPath, _listLoadedFile, configDoc, Requirement::Required ) == false )
            return false;

        BLOCK( "Load Base Arguments from Config" )
        {
            _listBaseArgument = ParserConfigInternal::loadArgsFromDocument( configDoc );
        }

        BLOCK( "Load parsing / tuning" )
        {
            ParserConfigInternal::applyConfigSection( *this, configDoc, jsonkey::kParsing, ParserConfigInternal::applyParsingSection );
            ParserConfigInternal::applyConfigSection( *this, configDoc, jsonkey::kTuning, ParserConfigInternal::applyTuningSection );
            if ( ParserConfigInternal::hasRequiredValues( *this, configPath.str() ) == false )
                return false;
        }

        BLOCK( "Load force_include" )
        {
            ParserConfigInternal::appendUnique( _listForceInclude, ParserConfigInternal::loadForceIncludeFromDocument( configDoc ) );
        }

        if ( _listBaseArgument.empty() )
        {
            SW_LOG_ERROR_ID( "ParserConfig.NoParserArgsAvailable", "No parser_args available (config empty)." );
            return false;
        }

        BLOCK( "Target Macros" )
        {
            // 헤더는 CMake 가 정의하는 타깃 매크로만 읽고 `Core/Base/TargetMacroCheck.h` 가 그것을 실제 컴파일러와 대조한다.
            // libclang 은 CMake 를 거치지 않으므로 대상 빌드의 매크로 · 트리플 · 시스템 헤더를 CMake 가 `--target-argument` 로 넘긴다(ReflectionCodeGen.cmake).
            // 파서 자신의 매크로를 쓰지 않는다 — 교차 빌드(웹 · Android)는 호스트에서 지은 파서가 다른 대상을 읽는다. libclang 은 언제나 clang 이다.
            for ( const string& targetArgument : listTargetArgument )
            {
                _listBaseArgument.push_back( targetArgument );
            }
            // 타깃의 컴파일 옵션(clang-cl 의 `/GR-` · `/EHsc` · `-clang:…` 등)은 표 `target_options` 가 libclang 이 받는 꼴로 바꾼다. 표에 없는 옵션
            // (경고 · 최적화 · 코드 생성 · `/FI`)은 파싱 뜻이 없어 버린다 — 옵션마다 손으로 파서 설정에 다시 적지 않는다.
            if ( ParserConfigInternal::appendTargetArgs( configDoc, configPath.str(), listTargetFlag, _listBaseArgument ) == false )
                return false;
            _listBaseArgument.emplace_back( "-DSW_COMPILER_CLANG" );
        }

        if ( appendResourceDir() == false )
            return false;

        SW_LOG_TRACE_ID( "ParserConfig.LoadedClangConfigBase", "Loaded clang config (%# base args).", static_cast<uint32>( _listBaseArgument.size() ) );
        return true;
    }

    bool ParserConfig::appendResourceDir()
    {
#if !defined( SW_LIBCLANG_RESOURCE_DIR )
    #error "SW_LIBCLANG_RESOURCE_DIR is defined by Source/Programs/ReflectionParser/CMakeLists.txt (sw_find_libclang)"
#endif
        // 빌드 뒤 LLVM 을 옮기거나 지웠으면 여기서 멈춘다. 그대로 넘기면 UCRT stddef.h 같은 엉뚱한 자리에서 libclang 오류가 난다.
        const AbsolutePath resourceDir = FileUtil::toDiskPath( SW_LIBCLANG_RESOURCE_DIR );
        if ( FileUtil::isFolder( resourceDir.join( "include" ) ) == false )
        {
            SW_LOG_ERROR_ID( "ParserConfig.NoClangResourceDir", "clang built-in headers '%#/include' are missing - the parser was built against that LLVM; rebuild ReflectionParser",
                             resourceDir.str() );
            return false;
        }
        _listBaseArgument.emplace_back( ParserConfigInternal::kResourceDir );
        _listBaseArgument.emplace_back( resourceDir.str() );
        return true;
    }

    vector<string> ParserConfig::makeArgs( const vector<string>& listIncludePath ) const
    {
        vector<string> listArgument;
        listArgument.reserve( _listBaseArgument.size() + listIncludePath.size() + _listForceInclude.size() * 2 );
        listArgument.insert( listArgument.end(), _listBaseArgument.begin(), _listBaseArgument.end() );
        for ( const string& includePath : listIncludePath )
        {
            StringBuilder<constant::buffer::kMax1024> argument;
            argument.appendFormat( "%#%#", ParserConfigInternal::kIncludePrefix, includePath );
            listArgument.emplace_back( argument.view() );
        }
        for ( const string& forceInclude : _listForceInclude )
        {
            listArgument.emplace_back( ParserConfigInternal::kForceInclude );
            listArgument.push_back( forceInclude );
        }
        return listArgument;
    }

    bool ParserConfig::isCheckSkipped( const string_view headerPath ) const
    {
        return ParserConfigInternal::hasAnyPathPart( headerPath, _listCheckSkipPath );
    }

    bool ParserConfig::isDevStateExempt( const string_view headerPath ) const
    {
        return ParserConfigInternal::hasAnyPathPart( headerPath, _listDevStateExemptPath );
    }

    bool ParserParams::parse( const int32 argc, utf8* argv[] )
    {
        // 상대 경로는 기동 폴더 기준이다(CommandLineDiskPath). 빌드 체계는 절대 경로만 넘긴다.
        const optional<AbsolutePath> baseFolder = AbsolutePath::tryMake( FileUtil::getCurrentPath().str() );
        if ( baseFolder.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ParserParams.NoStartupDirectory", "Could not read the startup directory - path arguments cannot be resolved." );
            return false;
        }

        CommandLine commandLine;
        // CMake 는 인자를 응답 파일로 넘긴다. Windows 명령 줄 한도(32767 자)를 입력 헤더가 많으면 넘기 때문이다.
        commandLine.setResponseFileReader( []( const AbsolutePath& filePath, string& outText )
        { return FileUtil::readTextFile( filePath, outText ).has_value(); } );
        ParserConfigInternal::registerArguments( commandLine );
        commandLine.parse( argc, argv, *baseFolder );
        // 파서에는 전역 변수가 없다. `gv_` 로 시작하는 모르는 인자도 보류하지 않고 거절한다.
        const vector<string> listPendingGlobal = commandLine.collectPendingGlobalNames();
        if ( commandLine.getParseErrors().empty() == false || listPendingGlobal.empty() == false )
        {
            for ( const string& error : commandLine.getParseErrors() )
            {
                SW_LOG_ERROR_ID( "ParserParams.BadArgument", "%#", error );
            }
            for ( const string& name : listPendingGlobal )
            {
                SW_LOG_ERROR_ID( "ParserParams.UnknownGlobalArgument", "No argument matches %#", name );
            }
            return false;
        }
        ParserConfigInternal::readArguments( commandLine, *this );

        // 사용법만 묻는 실행 — 필수 인자를 따지지 않는다.
        if ( _bHelp )
            return true;

        if ( isBuiltinsGenMode() )
            return ParserConfigInternal::isGiven( _moduleName, cli::kModule, cli::kEmitBuiltinsGen );

        if ( _bBakePCH == false && _listInputFile.empty() )
        {
            SW_LOG_ERROR_ID( "ParserParams.NoFilesSpecified", "No %# files specified.", cli::kInput );
            return false;
        }
        // 필수 인자가 빠지면 시작할 때 이유를 알린다.
        const utf8* pMode = _bBakePCH ? cli::kBakePCH : cli::kInput;
        return ParserConfigInternal::isGiven( _outputDir.str(), cli::kOutput, pMode ) &&
               ParserConfigInternal::isGiven( _intermediateDir.str(), cli::kIntermediate, pMode ) &&
               ParserConfigInternal::isGiven( _configPath.str(), cli::kConfig, pMode ) &&
               ParserConfigInternal::isGiven( _moduleName, cli::kModule, pMode ) && hasTargetArgs( pMode );
    }

    bool ParserParams::hasTargetArgs( const utf8* pMode ) const
    {
        if ( _listTargetArgument.empty() == false )
            return true;
        SW_LOG_ERROR_ID( "ParserParams.NoTargetArgs", "%# requires %# (the build target's macros - CMake passes them; the parser does not guess from its own host build).", pMode, cli::kTargetArgument );
        return false;
    }

    void ParserParams::printUsage()
    {
        StringBuilder<constant::buffer::kMax4096> out;
        out.append( "Usage: ReflectionParser --input <header.h> ... --output <dir> --intermediate <dir> --module <name> --config <file> [...]\n" );
        out.append( "   or: ReflectionParser --bake-pch --output <dir> --intermediate <dir> --module <name> --config <file> [...]\n" );
        out.append( "   or: ReflectionParser --module <name> --emit-builtins-gen <file.cpp>\n" );
        out.append( "  @<file>  read more arguments from a response file, one per line\n" );
        for ( const OptionRow& row : kArrOptionRow )
        {
            out.appendFormat( "  %# %#  %#\n", row._pFlag, row._pValueName, row._pHelp );
        }
        for ( const SwitchRow& row : kArrSwitchRow )
        {
            out.appendFormat( "  %#  %#\n", row._pFlag, row._pHelp );
        }
        (void)Process::writeStandardOutput( out.view() ); // 사용법 글 — 못 쓰면 알릴 곳이 없다
    }
} // namespace sw
