/**
 * @file ParserConfig.h
 * @brief parser_config.defaults.json(+ 로컬 parser_config.json)과 toolchain_config.json 에서 읽은 설정입니다.
 * @details clang 인자 · SDK 경로 · 코드젠 표식 · 튜닝이 여기 있습니다(타입의 모듈은 CMake 가 `--module` 로 넘긴다). 파서 실행 한 번에 한 번 읽어
 *          `ParserSession::_config` 로 내려 보냅니다(프로세스 전역으로 두지 않습니다).
 *          설정 파일 이름 · CLI 플래그 · 설정 JSON 키(`parserpath` · `cli` · `jsonkey`)도 여기 둔다 — cmake/Modules/Build/ReflectionCodeGen.cmake · parser_config.defaults.json 과 맞춘다.
 */
#pragma once
#include "Core/Path/AbsolutePath.h"

#include "Engine/EngineMinimal.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    /** @brief parser/engine config에서 로드한 clang·경로·emit·tuning 입니다. */
    struct ParserConfig
    {
        vector<string> _listBaseArg;
        vector<string> _listForceInclude;
        string         _llvmClangRel;
        string         _clangIncludeRel;
        string         _msvcIncludeRel;
        string         _winSdkIncludeRel;
        string         _winSdkUcrtRel;
        string         _flagIncludePrefix;
        string         _flagIsystem;
        string         _flagResourceDir;
        string         _flagForceInclude;
        string         _flagFmsCompatibility;
        string         _flagFmsExtensions;
        string         _flagFmsCompatVersionPrefix;
        vector<string> _listComponentBaseType;
        vector<string> _listTypeStripPrefix;
        /** @brief 이름 · 경로 칸의 타입(소스에 적은 글에서 const · mutable · std:: · sw:: 를 뗀 것)입니다. 이 칸의 C++ 문자열 기본값은 Required 이거나 DefaultName 이어야 한다. */
        vector<string> _listNameFieldSkipFolder; ///< 이름 · 경로 칸 기본값을 보지 않는 폴더 이름(테스트 형식은 기본값 자체를 시험한다)
        vector<string> _listStateSkipPath;       ///< 멤버의 상태 선언을 묻지 않는 헤더 경로 조각(테스트 형식 · 아직 옮기지 않은 게임과 디렉터)
        /**
         * @brief 실제로 읽은 설정 파일들입니다.
         * @details 설정도 산출물의 입력입니다. 코드젠 표식 · 금지 타입 메시지가 여기서 오므로 증분 판정이 이 파일들의
         *          시각도 봅니다 — 보지 않으면 설정을 고쳐도 산출물이 옛 모양으로 남습니다(CMake 는 DEPENDS 로 파서를 다시 부르지만
         *          파서가 스스로 "최신" 이라며 건너뛴다).
         */
        vector<AbsolutePath> _listLoadedFile;
        /**
         * @brief 묶음 파싱이 실패해 헤더마다 다시 파싱할 때 동시에 여는 TU 의 상한입니다(`tuning.max_parallel_parses`, 필수).
         * @details TU 하나가 엔진 공통 헤더 전체를 들고 메모리 대역을 나눠 쓴다 — 16 개를 함께 돌리면 한 파싱이 1.0 초에서 2.1 초로 늘었다(`ReflectionPipeline::parsePending` 주석의 실측).
         *          예전에는 하드웨어 스레드 수만큼 띄웠다(상한 없음). 값은 측정 후보다(S8) — 최대 RSS · 전체 시간을 재 고친다.
         */
        uint32 _maxParallelParses;
        /**
         * @brief 모듈 PCH(`pch.h`)를 굽는 번역 단위 수의 하한입니다(`tuning.min_translation_units_for_pch`, 필수 · 2 이상).
         * @details 번역 단위가 적으면 굽기 · 저장 · 읽기 비용이 아낀 파싱보다 크다 — 헤더 묶음 하나와 .cpp 하나인 키트는 PCH 로 3.5~4.2 초가 들었다(통합 측정, 대부분 pch).
         */
        uint32                  _minTranslationUnitsForPch;
        uint8                   _bLoaded  : 1;
        [[maybe_unused]] uint8  _reserved : 7;
        [[maybe_unused]] uint16 _padding;

        ParserConfig() noexcept;

        /**
         * @brief 커밋된 기본 설정(`--config`, 절대 경로)과 그 옆의 로컬 설정 · 툴체인 설정을 읽고 대상 인자(`--target-arg`)를 붙입니다. 플랫폼별 인자는 대상 매크로의 플랫폼으로 고른다.
         * @return 절대 경로가 아니거나, 기본 설정이 없거나 깨졌거나, 필수 값이 빠졌거나, clang 인자가 없으면 이유를 알리고 false. 코드에 기본값을 두지 않는다.
         *         false 면 설정은 부르기 전 그대로다(새 값에 읽어 옮긴다 — 앞 읽기의 칸이 빠진 키의 값으로 남지 않는다).
         */
        [[nodiscard]] bool load( const AbsolutePath& defaultsPath, const vector<string>& listTargetArg, const vector<string>& listTargetOption );

        /**
         * @brief 기본 인자에 포함 경로와 강제 include 를 붙여 최종 clang 인자를 만듭니다.
         * @param listIncludePath 추가 include 경로 목록
         */
        vector<string> makeArgs( const vector<string>& listIncludePath ) const;

        /** @brief 헤더 경로 @p headerPath 가 이름 · 경로 칸 기본값을 보지 않는 폴더(`_listNameFieldSkipFolder`) 아래인지 봅니다. */
        [[nodiscard]] bool isNameFieldCheckSkipped( string_view headerPath ) const;
        /** @brief 헤더 경로 @p headerPath 가 멤버의 상태 선언을 묻지 않는 경로 조각(`_listStateSkipPath`)을 가졌는지 봅니다. */
        [[nodiscard]] bool isStateDeclarationSkipped( string_view headerPath ) const;

    private:
        /** @brief 빈 설정에 문서들을 읽습니다(`load` 가 새 값에 부른다). 실패 규칙은 `load` 와 같다. */
        [[nodiscard]] bool readDocuments( const AbsolutePath& defaultsPath, const vector<string>& listTargetArg, const vector<string>& listTargetOption );
        /**
         * @brief LLVM 내장 헤더 자리(`-resource-dir` · 그 include)와, 대상이 Windows 면 MSVC · Windows SDK(ucrt) 시스템 헤더 자리를 기본 인자에 더합니다.
         * @details 설정 문서를 읽고 합치는 일(`load`)과 갈라 둔 툴체인 찾기다(ParserConfigToolchain.cpp). LLVM 경로가 비면 환경 변수에서 찾는다.
         */
        void appendToolchainIncludes( string llvmPath, const string& msvcToolsDir, const string& winSdkDir, const string& winSdkVer, string_view platformParserKey );
    };
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // path — config 파일 이름 (ConfigConstants)
    // ------------------------------------------------------------------------------
    namespace parserpath
    {
        inline constexpr const utf8* kParserConfig         = sw::config::kFileParserConfig;
        inline constexpr const utf8* kParserConfigDefaults = sw::config::kFileParserDefaults;
        /** @brief Environment 툴체인 캐시 Config/Environment/toolchain_config.json */
        inline constexpr const utf8* kToolchainConfig = sw::config::kFileEnvToolchainConfig;
    } // namespace parserpath

    // ------------------------------------------------------------------------------
    // parse — CLI 플래그 (cmake/Modules/Build/ReflectionCodeGen.cmake 계약)
    // ------------------------------------------------------------------------------
    namespace cli
    {
        inline constexpr const utf8* kInput           = "--input";
        inline constexpr const utf8* kOutput          = "--output";
        inline constexpr const utf8* kInclude         = "--include";
        inline constexpr const utf8* kBuiltins        = "--builtins";
        inline constexpr const utf8* kModule          = "--module";
        inline constexpr const utf8* kConfig          = "--config";
        inline constexpr const utf8* kEmitTemplates   = "--emit-templates";
        inline constexpr const utf8* kEmitBuiltinsGen = "--emit-builtins-gen";
        inline constexpr const utf8* kDepfile         = "--depfile";
        inline constexpr const utf8* kModuleLocal     = "--module-local";
        inline constexpr const utf8* kTargetArg       = "--target-arg";
        inline constexpr const utf8* kTargetOption    = "--target-option";
    } // namespace cli

    // emit — *.tpl 골격 이름은 `EmitTemplate`(EmitTemplateStore.h) 열거형 하나다.

    // ------------------------------------------------------------------------------
    // parse — parser JSON 섹션/키 (defaults.json 스키마)
    // ------------------------------------------------------------------------------
    namespace jsonkey
    {
        // 중첩 스키마
        inline constexpr const utf8* kParserArgsSection  = "parser_args";
        inline constexpr const utf8* kArgsDefault        = "default";
        inline constexpr const utf8* kArgsPlatform       = "platform";
        inline constexpr const utf8* kArgsExtra          = "extra";
        inline constexpr const utf8* kArgsForceInclude   = "force_include";
        inline constexpr const utf8* kPaths              = "paths";
        inline constexpr const utf8* kClangFlags         = "clang_flags";
        inline constexpr const utf8* kParsing            = "parsing";
        inline constexpr const utf8* kTuning             = "tuning";
        inline constexpr const utf8* kTargetOptionMap    = "target_options";
        inline constexpr const utf8* kTargetOptionPass   = "target_option_pass_prefixes";
        inline constexpr const utf8* kTargetOptionIgnore = "target_option_ignored_prefixes";

        // paths.*
        inline constexpr const utf8* kLlvmClangRel     = "llvm_clang_rel";
        inline constexpr const utf8* kClangIncludeRel  = "clang_include_rel";
        inline constexpr const utf8* kMsvcIncludeRel   = "msvc_include_rel";
        inline constexpr const utf8* kWinSdkIncludeRel = "winsdk_include_rel";
        inline constexpr const utf8* kWinSdkUcrtRel    = "winsdk_ucrt_rel";

        // clang_flags.*
        inline constexpr const utf8* kFlagIncludePrefix      = "include_prefix";
        inline constexpr const utf8* kFlagIsystem            = "isystem";
        inline constexpr const utf8* kFlagResourceDir        = "resource_dir";
        inline constexpr const utf8* kFlagForceInclude       = "force_include";
        inline constexpr const utf8* kFlagFmsCompatibility   = "fms_compatibility";
        inline constexpr const utf8* kFlagFmsExtensions      = "fms_extensions";
        inline constexpr const utf8* kFlagFmsCompatVerPrefix = "fms_compat_version_prefix";

        // parsing.*
        inline constexpr const utf8* kParsingComponentBaseTypes   = "component_base_types";
        inline constexpr const utf8* kParsingTypeStripPrefixes    = "type_strip_prefixes";
        inline constexpr const utf8* kParsingNameFieldSkipFolders = "name_field_skip_folders";
        inline constexpr const utf8* kParsingStateSkipPaths       = "state_declaration_skip_paths";

        // tuning.*
        inline constexpr const utf8* kMaxParallelParses         = "max_parallel_parses";
        inline constexpr const utf8* kMinTranslationUnitsForPch = "min_translation_units_for_pch";

        // toolchain_config.json
        inline constexpr const utf8* kLlvmPath          = sw::config::kKeyLlvmPath;
        inline constexpr const utf8* kMsvcToolsDir      = sw::config::kKeyMsvcToolsDir;
        inline constexpr const utf8* kWindowsSdkDir     = sw::config::kKeyWindowsSdkDir;
        inline constexpr const utf8* kWindowsSdkVersion = sw::config::kKeyWindowsSdkVersion;
        inline constexpr const utf8* kEnvLlvmDir        = "LLVM_DIR";
        inline constexpr const utf8* kEnvLlvmHome       = "LLVM_HOME";
    } // namespace jsonkey

} // namespace sw
