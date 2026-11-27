/**
 * @file ParserOptions.h
 * @brief ReflectionParser 의 명령줄 인자입니다. 플래그 하나는 ParserOptions.cpp 의 표 한 줄입니다.
 * @details 표 한 줄이 `CommandLine` 등록 · 읽기와 사용법을 함께 만듭니다. 사용법 문구를 따로 손으로 적으면 플래그가 빠집니다.
 *          해석(응답 파일 · `--key <값>` · 되풀이 값)은 Core `CommandLine` 하나가 한다.
 */
#pragma once
#include "Core/Path/AbsolutePath.h"

#include "Engine/EngineMinimal.h"

namespace sw
{
    struct ParserOptions
    {
        vector<AbsolutePath> _listInputFile;       ///< --input (여러 번)
        vector<string>       _listIncludePath;     ///< --include (여러 번)
        vector<string>       _listTargetArg;       ///< --target-arg (여러 번): 빌드 대상을 그리는 clang 인자(타깃 매크로 `-D` · `--target=` · `--sysroot=` · `-isystem`). CMake 가 대상 빌드의 값으로 넘긴다 — 파서가 자기(호스트) 빌드로 추측하지 않는다(교차 빌드)
        vector<string>       _listTargetOption;    ///< --target-option (여러 번): 그 타깃의 컴파일 옵션 그대로(CMake 의 COMPILE_OPTIONS). 설정의 `target_options` 표가 libclang 인자로 바꾸고, 표에 없는 것은 파싱에 뜻이 없어 버린다
        AbsolutePath         _outputDir;           ///< --output
        AbsolutePath         _builtinsPath;        ///< --builtins
        AbsolutePath         _configPath;          ///< --config: 커밋된 parser_config.defaults.json 의 절대 경로(로컬 · 툴체인 설정은 그 옆)
        AbsolutePath         _emitTemplatesDir;    ///< --emit-templates
        string               _moduleName;          ///< --module: 이 대상의 타입이 오르는 런타임 모듈 이름(CMake 가 정한다 - 경로로 추측하지 않는다)
        AbsolutePath         _emitBuiltinsGenPath; ///< --emit-builtins-gen: ReflectBuiltins.gen.cpp 만 쓰는 모드
        AbsolutePath         _depfilePath;         ///< --depfile: 입력들이 include 한 헤더를 Makefile 꼴 의존 파일로 쓴다(빌드 체계의 DEPFILE)
        bool                 _bDump{ false };      ///< --dump: 최신이어도 다시 파싱하고, 헤더마다 뽑은 것을 사람이 읽는 꼴로 찍는다.
        bool                 _bHelp{ false };      ///< --help: 사용법만 찍고 끝낸다.
        bool                 _bModuleLocal{ false };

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

        /** @brief 대상 인자가 있으면 true, 없으면 이유를 알리고 false 입니다. */
        [[nodiscard]] bool hasTargetArgs() const;

        /** @brief ReflectBuiltins.gen.cpp 만 쓰는 모드인지 봅니다. */
        bool isBuiltinsGenMode() const noexcept { return _emitBuiltinsGenPath.empty() == false; }
    };
} // namespace sw
