#include "pch.h"

#include "Programs/ReflectionParser/Config/ParserParams.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"

namespace sw
{
    namespace
    {
        /** @brief 플래그 한 줄입니다. 글 하나(`_pValue`) · 글 목록(`_pList`) · 디스크 경로 하나(`_pPath`) · 디스크 경로 목록(`_pPathList`) 중 하나를 가리킵니다. */
        struct OptionRow
        {
            const utf8* _pFlag;
            string ParserParams::* _pValue;
            vector<string> ParserParams::* _pList;
            AbsolutePath ParserParams::* _pPath;
            vector<AbsolutePath> ParserParams::* _pPathList;
            const utf8*                          _pValueName;
            const utf8*                          _pHelp;
        };

        constexpr OptionRow kArrOptionRow[] = {
            {          cli::kInput,                    nullptr,                            nullptr,                             nullptr, &ParserParams::_listInputFile,            "<header.h>",                                                                      "header or .cpp to parse (repeatable)"},
            {         cli::kOutput,                    nullptr,                            nullptr,           &ParserParams::_outputDir,                       nullptr,                 "<dir>",                                                                  "directory for .gen.cpp / .gen.h / stamps"},
            {        cli::kInclude,                    nullptr,    &ParserParams::_listIncludePath,                             nullptr,                       nullptr,                 "<dir>",                                                                           "clang include path (repeatable)"},
            {         cli::kConfig,                    nullptr,                            nullptr,          &ParserParams::_configPath,                       nullptr,   "<abs defaults.json>",                       "committed parser_config.defaults.json (local and toolchain settings sit next to it)"},
            {       cli::kBuiltins,                    nullptr,                            nullptr,        &ParserParams::_builtinsPath,                       nullptr, "<ReflectBuiltins.xxx>",                                                                        "scalar aliases and container rules"},
            {  cli::kEmitTemplates,                    nullptr,                            nullptr,    &ParserParams::_emitTemplatesDir,                       nullptr,                 "<dir>",                                                                                 "Templates/*.tpl directory"},
            {         cli::kModule, &ParserParams::_moduleName,                            nullptr,                             nullptr,                       nullptr,                "<name>",                                       "runtime module the types register under (the CMake target's module)"},
            {cli::kEmitBuiltinsGen,                    nullptr,                            nullptr, &ParserParams::_emitBuiltinsGenPath,                       nullptr,            "<file.cpp>",                                                               "only write ReflectBuiltins.gen.cpp and exit"},
            { cli::kTargetArgument,                    nullptr, &ParserParams::_listTargetArgument,                             nullptr,                       nullptr,           "<clang arg>", "clang argument describing the build target: -D target macro, --target=, --sysroot=, -isystem (repeatable)"},
            {   cli::kTargetOption,                    nullptr,   &ParserParams::_listTargetOption,                             nullptr,                       nullptr,      "<compile option>",      "the target's compile option as CMake has it; target_options maps it to a clang argument (repeatable)"},
            {        cli::kDepfile,                    nullptr,                            nullptr,         &ParserParams::_depfilePath,                       nullptr,              "<file.d>",                                          "write the headers the inputs include as a Makefile-style depfile"},
        };

        /** @brief 값 없이 켜는 플래그 한 줄입니다. */
        struct SwitchRow
        {
            const utf8* _pFlag;
            bool ParserParams::* _pSwitch;
            const utf8*          _pHelp;
        };

        constexpr SwitchRow kArrSwitchRow[] = {
            {         "--dump",        &ParserParams::_bDump,                                            "re-parse even up-to-date inputs and print what was extracted per header"},
            {cli::kModuleLocal, &ParserParams::_bModuleLocal, "the target's types never cross a module boundary (executable, game module), so bus body types need no export macro"},
            {         "--help",        &ParserParams::_bHelp,                                                                                          "print this usage and exit"},
            {             "-h",        &ParserParams::_bHelp,                                                                                                     "same as --help"},
        };

        struct ParserParamsInternal
        {
            /** @brief 표의 줄마다 인자 하나를 등록합니다. 값은 CMake 가 넘기는 꼴(`--input <파일>`)이라 다음 인자로도 받는다. */
            static void registerArguments( CommandLine& commandLine )
            {
                constexpr CommandLineValueForm kForm = CommandLineValueForm::JoinedOrSeparate;
                for ( const OptionRow& row : kArrOptionRow )
                {
                    const string_view name = CommandLine::getArgumentName( row._pFlag );
                    if ( row._pValue != nullptr )
                        commandLine.addArgument( { name }, string{}, kForm );
                    else if ( row._pList != nullptr )
                        commandLine.addArgument( { name }, vector<string>{}, kForm );
                    else if ( row._pPath != nullptr )
                        commandLine.addArgument( { name }, CommandLineDiskPath{}, kForm );
                    else
                        commandLine.addArgument( { name }, vector<CommandLineDiskPath>{}, kForm );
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
                    const string_view name = CommandLine::getArgumentName( row._pFlag );
                    if ( row._pValue != nullptr )
                        (void)commandLine.getArgument( name, outParams.*row._pValue );
                    else if ( row._pList != nullptr )
                        (void)commandLine.getArgument( name, outParams.*row._pList );
                    else if ( row._pPath != nullptr )
                        (void)commandLine.getArgument( name, outParams.*row._pPath );
                    else
                        (void)commandLine.getArgument( name, outParams.*row._pPathList );
                }
                for ( const SwitchRow& row : kArrSwitchRow )
                {
                    bool bValue = false;
                    if ( commandLine.getArgument( CommandLine::getArgumentName( row._pFlag ), bValue ) && bValue )
                        outParams.*row._pSwitch = true;
                }
            }

            /** @brief 비어 있으면 무엇이 빠졌는지 알리고 false 입니다. */
            static bool isGiven( string_view value, const utf8* pFlag, const utf8* pMode )
            {
                if ( value.empty() == false )
                    return true;
                SW_LOG_ERROR_ID( "ParserOptions.Requires", "%# requires %#.", pMode, pFlag );
                return false;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool ParserParams::parse( const int32 argc, utf8* argv[] )
    {
        // 상대 경로는 기동 폴더 기준이다(CommandLineDiskPath). 빌드 체계는 절대 경로만 넘긴다.
        const optional<AbsolutePath> baseFolder = AbsolutePath::tryMake( FileUtil::getCurrentPath().str() );
        if ( baseFolder.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ParserOptions.NoStartupDirectory", "Could not read the startup directory - path arguments cannot be resolved." );
            return false;
        }

        CommandLine commandLine;
        // CMake 는 인자를 응답 파일로 넘긴다. Windows 명령 줄 한도(32767 자)를 입력 헤더가 많으면 넘기 때문이다.
        commandLine.setResponseFileReader( []( const AbsolutePath& filePath, string& outText )
        { return FileUtil::readTextFile( filePath, outText ).has_value(); } );
        ParserParamsInternal::registerArguments( commandLine );
        commandLine.parse( argc, argv, *baseFolder );
        // 파서에는 전역 변수가 없다. `gv_` 로 시작하는 모르는 인자도 보류하지 않고 거절한다.
        const vector<string> listPendingGlobal = commandLine.collectPendingGlobalNames();
        if ( commandLine.getParseErrors().empty() == false || listPendingGlobal.empty() == false )
        {
            for ( const string& error : commandLine.getParseErrors() )
            {
                SW_LOG_ERROR_ID( "ParserOptions.BadArgument", "%#", error );
            }
            for ( const string& name : listPendingGlobal )
            {
                SW_LOG_ERROR_ID( "ParserOptions.UnknownGlobalArgument", "No argument matches %#", name );
            }
            return false;
        }
        ParserParamsInternal::readArguments( commandLine, *this );

        // 사용법만 묻는 실행 — 필수 인자를 따지지 않는다.
        if ( _bHelp )
            return true;

        if ( isBuiltinsGenMode() )
        {
            return ParserParamsInternal::isGiven( _builtinsPath.str(), cli::kBuiltins, cli::kEmitBuiltinsGen ) &&
                   ParserParamsInternal::isGiven( _emitTemplatesDir.str(), cli::kEmitTemplates, cli::kEmitBuiltinsGen ) &&
                   ParserParamsInternal::isGiven( _moduleName, cli::kModule, cli::kEmitBuiltinsGen );
        }

        if ( _listInputFile.empty() )
        {
            SW_LOG_ERROR_ID( "ParserOptions.NoFilesSpecified", "No %# files specified.", cli::kInput );
            return false;
        }
        // 필수 인자가 빠지면 시작할 때 이유를 알린다.
        return ParserParamsInternal::isGiven( _outputDir.str(), cli::kOutput, cli::kInput ) &&
               ParserParamsInternal::isGiven( _builtinsPath.str(), cli::kBuiltins, cli::kInput ) &&
               ParserParamsInternal::isGiven( _configPath.str(), cli::kConfig, cli::kInput ) &&
               ParserParamsInternal::isGiven( _emitTemplatesDir.str(), cli::kEmitTemplates, cli::kInput ) &&
               ParserParamsInternal::isGiven( _moduleName, cli::kModule, cli::kInput ) && hasTargetArgs();
    }

    bool ParserParams::hasTargetArgs() const
    {
        if ( _listTargetArgument.empty() == false )
            return true;
        SW_LOG_ERROR_ID( "ParserOptions.NoTargetArgs", "%# requires %# (the build target's macros - CMake passes them; the parser does not guess from its own host build).", cli::kInput, cli::kTargetArgument );
        return false;
    }

    void ParserParams::printUsage()
    {
        StringBuilder<constant::buffer::kMax4096> out;
        out.append( "Usage: ReflectionParser --input <header.h> ... --output <dir> --module <name> --config <file> --emit-templates <dir> [...]\n" );
        out.append( "   or: ReflectionParser --builtins <file> --emit-templates <dir> --module <name> --emit-builtins-gen <file.cpp>\n" );
        out.append( "  @<file>  read more arguments from a response file, one per line\n" );
        for ( const OptionRow& row : kArrOptionRow )
        {
            out.appendFormat( "  %# %#  %#\n", row._pFlag, row._pValueName, row._pHelp );
        }
        for ( const SwitchRow& row : kArrSwitchRow )
        {
            out.appendFormat( "  %#  %#\n", row._pFlag, row._pHelp );
        }
        (void)std::fwrite( out.c_str(), 1, out.size(), stdout );
        (void)std::fflush( stdout );
    }
} // namespace sw
