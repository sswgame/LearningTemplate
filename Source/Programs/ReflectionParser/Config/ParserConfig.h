/**
 * @file ParserConfig.h
 * @brief ParserConfig.json 에서 읽은 설정과 명령줄 인자(`ParserParams`)입니다.
 * @details clang 인자 · 코드젠 표식 · 튜닝이 여기 있습니다(타입의 모듈은 CMake 가 `--module` 로 넘긴다). 시스템 헤더 자리는 설정에 없다(`appendResourceDir`). 파서 실행 한 번에 한 번 읽어
 *          `ParserSession::_config` 로 내려 보냅니다(프로세스 전역으로 두지 않습니다).
 *          CLI 플래그(`cli`)도 여기 둔다 — cmake/Modules/Build/ReflectionCodeGen.cmake 와 맞춘다. 설정 JSON 키는 읽는 곳(ParserConfig.cpp)에 있다.
 */
#pragma once
#include "Core/CoreMinimal.h"
#include "Core/Path/AbsolutePath.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    /** @brief parser/engine config에서 로드한 clang·경로·emit·tuning 입니다. */
    struct ParserConfig
    {
        vector<string> _listBaseArgument;
        vector<string> _listForceInclude;
        vector<string> _listComponentBaseType;
        /** @brief 서브시스템 기반 형식입니다. 그 파생은 생성자를 반사하지 않는다 — 컬렉션이 만들고, 생성자 인자(빌린 참조)는 반사 값이 아니다. */
        vector<string> _listSubsystemBaseType;
        /** @brief 짝 클래스(런타임 형식의 개발 명령 · 감시 값을 Dev 쪽에서 얹는 형식)의 기반 형식입니다. */
        vector<string> _listDevEntryExtensionBaseType;
        vector<string> _listTypeStripPrefix;
        /** @brief 이름 · 경로 칸 기본값과 멤버의 상태 선언을 묻지 않는 헤더 경로 조각입니다(단위 테스트 형식은 기본값 · 선언 없는 값 자체를 시험한다). */
        vector<string> _listCheckSkipPath;
        /** @brief `CustomSave` 칸의 형식이어도 반사 표지를 요구하지 않는 형식의 헤더 경로 조각입니다(리플렉션을 쓰지 못하는 아래 층). 그 값은 개발 화면에 형식 이름만 보인다. */
        vector<string> _listDevStateExemptPath;
        /**
         * @brief 실제로 읽은 설정 파일들입니다.
         * @details 설정도 산출물의 입력입니다. 코드젠 표식 · 금지 타입 메시지가 여기서 오므로 증분 판정이 이 파일들의
         *          시각도 봅니다 — 보지 않으면 설정을 고쳐도 산출물이 옛 모양으로 남습니다(CMake 는 DEPENDS 로 파서를 다시 부르지만
         *          파서가 스스로 "최신" 이라며 건너뛴다).
         */
        vector<AbsolutePath> _listLoadedFile;
        /**
         * @brief 한 실행이 동시에 파싱하는 번역 단위의 상한입니다(`tuning.max_parallel_parses`, 필수). 헤더 묶음도 그 하나다.
         * @details TU 하나가 엔진 공통 헤더를 파싱하므로 병렬 수가 늘면 메모리 대역폭 경쟁으로 각 파싱이 느려질 수 있다.
         *          상한을 바꾸려면 최대 RSS 와 전체 시간을 함께 측정한다.
         */
        uint32 _maxParallelParses;
        /**
         * @brief 모듈 PCH(`pch.h`)를 굽는 .cpp 입력 수의 하한입니다(`tuning.min_translation_units_for_pch`, 필수 · 2 이상). 헤더 묶음은 스스로 구운 PCH 를 읽지 않아 세지 않는다.
         * @details 번역 단위가 적으면 굽기 · 저장 · 읽기 비용이 아낀 파싱보다 크다 — 헤더 묶음 하나와 .cpp 하나인 키트는 PCH 로 3.5~4.2 초가 들었다(통합 측정, 대부분 pch).
         */
        uint32 _minTranslationUnitsForPCH;

        ParserConfig() noexcept;

        /**
         * @brief 커밋된 설정(`--config`, 절대 경로)을 읽고 대상 인자(`--target-arg`)를 붙입니다.
         * @return 절대 경로가 아니거나, 설정이 없거나 깨졌거나, 필수 값이 빠졌거나, clang 인자가 없거나, 내장 헤더 자리가 없으면 이유를 알리고 false. 코드에 기본값을 두지 않는다.
         *         false 면 설정은 부르기 전 그대로다(새 값에 읽어 옮긴다 — 앞 읽기의 칸이 빠진 키의 값으로 남지 않는다).
         */
        [[nodiscard]] bool load( const AbsolutePath& configPath, const vector<string>& listTargetArgument, const vector<string>& listTargetFlag );

        /**
         * @brief 기본 인자에 포함 경로와 강제 include 를 붙여 최종 clang 인자를 만듭니다.
         * @param listIncludePath 추가 include 경로 목록
         */
        vector<string> makeArgs( const vector<string>& listIncludePath ) const;

        /** @brief 헤더 경로 @p headerPath 가 검사를 건너뛰는 경로 조각(`_listCheckSkipPath`)을 가졌는지 봅니다. */
        [[nodiscard]] bool isCheckSkipped( string_view headerPath ) const;
        /** @brief 헤더 경로 @p headerPath 의 형식이 반사 표지를 달 수 없는 층(`_listDevStateExemptPath`)의 것인지 봅니다. */
        [[nodiscard]] bool isDevStateExempt( string_view headerPath ) const;

    private:
        /** @brief 빈 설정에 문서들을 읽습니다(`load` 가 새 값에 부른다). 실패 규칙은 `load` 와 같다. */
        [[nodiscard]] bool readDocument( const AbsolutePath& configPath, const vector<string>& listTargetArgument, const vector<string>& listTargetFlag );
        /**
         * @brief 링크한 libclang 의 내장 헤더 자리(빌드가 구운 `SW_LIBCLANG_RESOURCE_DIR`)를 `-resource-dir` 로 기본 인자에 더합니다. 그 include 폴더가 없으면 false.
         * @details libclang(LLVM 20)은 드라이버에 argv[0] 으로 "clang" 만 넘겨 자기 위치로 내장 헤더를 찾지 못한다(CIndex.cpp 의 `clang_parseTranslationUnit_Impl`).
         *          MSVC · Windows SDK · sysroot 헤더는 넘기지 않는다. 드라이버가 대상 트리플로 스스로 찾는다(MSVC.cpp `AddClangSystemIncludeArgs`).
         */
        [[nodiscard]] bool appendResourceDir();
    };

    // ------------------------------------------------------------------------------
    // parse — CLI 플래그 (cmake/Modules/Build/ReflectionCodeGen.cmake 계약)
    // ------------------------------------------------------------------------------
    namespace cli
    {
        inline constexpr const utf8* kInput           = "--input";
        inline constexpr const utf8* kOutput          = "--output";
        inline constexpr const utf8* kIntermediate    = "--intermediate";
        inline constexpr const utf8* kInclude         = "--include";
        inline constexpr const utf8* kModule          = "--module";
        inline constexpr const utf8* kConfig          = "--config";
        inline constexpr const utf8* kEmitBuiltinsGen = "--emit-builtins-gen";
        inline constexpr const utf8* kDepfile         = "--depfile";
        inline constexpr const utf8* kModuleLocal     = "--module-local";
        inline constexpr const utf8* kFlagOps         = "--flag-ops";
        inline constexpr const utf8* kBelowEngine     = "--below-engine";
        inline constexpr const utf8* kTargetArgument  = "--target-arg";
        inline constexpr const utf8* kTargetOption    = "--target-option";
        inline constexpr const utf8* kBakePCH         = "--bake-pch";
        inline constexpr const utf8* kSharedPCH       = "--shared-pch";
        inline constexpr const utf8* kDump            = "--dump";
        inline constexpr const utf8* kHelp            = "--help";
    } // namespace cli

    /**
     * @brief ReflectionParser 의 명령줄 인자입니다. 플래그 하나는 ParserConfig.cpp 의 표 한 줄입니다.
     * @details 표 한 줄이 `CommandLine` 등록 · 읽기와 사용법을 함께 만듭니다. 사용법 문구를 따로 손으로 적으면 플래그가 빠집니다.
     *          해석(응답 파일 · `--key <값>` · 되풀이 값)은 Core `CommandLine` 하나가 한다.
     */
    struct ParserParams
    {
        vector<AbsolutePath> _listInputFile;       ///< --input (여러 번)
        vector<string>       _listIncludePath;     ///< --include (여러 번)
        vector<string>       _listTargetArgument;  ///< --target-arg (여러 번): 빌드 대상을 그리는 clang 인자(타깃 매크로 `-D` · `--target=` · `--sysroot=` · `-isystem`). CMake 가 대상 빌드의 값으로 넘긴다 — 파서가 자기(호스트) 빌드로 추측하지 않는다(교차 빌드)
        vector<string>       _listTargetFlag;      ///< --target-option (여러 번): 그 타깃의 컴파일 옵션 그대로(CMake 의 COMPILE_OPTIONS). 설정의 `target_options` 표가 libclang 인자로 바꾸고, 표에 없는 것은 파싱에 뜻이 없어 버린다
        AbsolutePath         _outputDir;           ///< --output: 컴파일되는 생성 파일(.cpp · .inl · .h)
        AbsolutePath         _intermediateDir;     ///< --intermediate: 빌드 도구만 읽는 것(스탬프 · 목록 · 실행 표식)
        AbsolutePath         _configPath;          ///< --config: 커밋된 ParserConfig.json 의 절대 경로
        string               _moduleName;          ///< --module: 이 대상의 타입이 오르는 런타임 모듈 이름(CMake 가 정한다 - 경로로 추측하지 않는다)
        AbsolutePath         _emitBuiltinsGenPath; ///< --emit-builtins-gen: ReflectBuiltins.gen.cpp 만 쓰는 모드
        AbsolutePath         _depfilePath;         ///< --depfile: 입력들이 include 한 헤더를 Makefile 꼴 의존 파일로 쓴다(빌드 체계의 DEPFILE)
        AbsolutePath         _sharedPCHPath;       ///< --shared-pch: 다른 단계가 `--bake-pch` 로 구운 PCH. 이 실행은 스스로 굽지 않고 모든 번역 단위가 이것을 읽는다
        bool                 _bBakePCH{ false };   ///< --bake-pch: 입력 없이 `pch.h` 만 `--output` 폴더의 `ReflectionParser.pch` 로 굽는 모드(타깃 여럿이 `--shared-pch` 로 읽는다)
        bool                 _bDump{ false };      ///< --dump: 최신이어도 다시 파싱하고, 헤더마다 뽑은 것을 사람이 읽는 꼴로 찍는다.
        bool                 _bHelp{ false };      ///< --help: 사용법만 찍고 끝낸다.
        bool                 _bModuleLocal{ false };
        bool                 _bFlagOps{ false };     ///< --flag-ops: ENUM(Flags) 트레이트 우산(FlagOps.gen.h)을 산출물로 쓴다
        bool                 _bBelowEngine{ false }; ///< --below-engine: Engine 아래 층 타깃이다 — 생성 코드가 Engine 헤더 · 고정 배치 스키마를 쓰지 않는다

        /**
         * @brief argv 를 `CommandLine` 으로 읽고 모드별 필수 인자를 확인합니다. `@파일` 은 응답 파일입니다(`CommandLine::parse`).
         * @return 모르는 인자 · 값 없는 플래그 · 풀 수 없는 경로 · 빠진 필수 인자가 있으면 이유를 알리고 false
         */
        [[nodiscard]] bool parse( int32 argc, utf8* argv[] );

        /**
         * @brief 표에서 만든 사용법을 표준 출력에 씁니다.
         * @details 로그가 아니라 `fwrite` 다 — 배포본은 Info 로그를 컴파일하지 않아(`SW_LOG_COMPILED_VERBOSITY`), 로그로 남기면
         *          Shipping 파서의 `--help` 가 아무것도 찍지 않는다.
         */
        static void printUsage();

        /** @brief ReflectBuiltins.gen.cpp 만 쓰는 모드인지 봅니다. */
        bool isBuiltinsGenMode() const noexcept { return _emitBuiltinsGenPath.empty() == false; }

    private:
        /** @brief 타깃 인자가 하나라도 있는지 봅니다. 없으면 @p pMode 가 그것을 요구한다는 오류를 남기고 false 입니다. */
        [[nodiscard]] bool hasTargetArgs( const utf8* pMode ) const;
    };
} // namespace sw
