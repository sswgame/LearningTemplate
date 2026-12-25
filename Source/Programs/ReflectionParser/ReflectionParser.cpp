#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Diagnostics/DataRaceReporter.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Backend/AsyncLogBackend.h"
#include "Core/Log/Logger.h"
#include "Core/Time/MonotonicClock.h"

#include "Programs/ReflectionParser/Config/ParserConfig.h"
#include "Programs/ReflectionParser/Emit/CodeGenerator.h"
#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"
#include "Programs/ReflectionParser/Run/ParserSession.h"
#include "Programs/ReflectionParser/Run/ReflectionPipeline.h"

namespace sw
{
    namespace
    {
        /**
         * @brief main 이 어디서 빠져나가든 로거를 내립니다.
         * @details 로거는 비동기라 내리지 않으면 마지막 메시지를 잃는데, 실패 경로일수록 그 메시지가 필요합니다. 조기 반환마다
         *          손으로 내리면 새 조기 반환을 넣는 사람이 잊습니다.
         */
        class ScopedLogger
        {
        public:
            ScopedLogger()
                : _logger{ sw::make_unique<sw::AsyncLogBackend>() }
            {
                _logger->initialize();
            }
            ~ScopedLogger() { _logger->shutdown(); }

            ScopedLogger( const ScopedLogger& )            = delete;
            ScopedLogger& operator=( const ScopedLogger& ) = delete;

        private:
            sw::unique_ptr<sw::AsyncLogBackend> _logger;
        };

        /** @brief 내장 표로 `ReflectBuiltins.gen.cpp` 를 씁니다(글은 `CodeGenerator`, 쓰기는 `GeneratedFileUtil`). */
        [[nodiscard]] bool writeReflectBuiltinsGen( const ParserParams& params )
        {
            if ( GeneratedFileUtil::writeIfChanged( params._emitBuiltinsGenPath, CodeGenerator::makeReflectBuiltinsText( params._moduleName ) ) == false )
                return false;
            SW_LOG_TRACE_ID( "ReflectBuiltinsLoader.EmittedTypeRegistrations", "Emitted TYPE registrations → %#", params._emitBuiltinsGenPath.str() );
            return true;
        }
    } // namespace
} // namespace sw

/**
 * @brief 설정 · 표를 읽고 입력을 처리합니다.
 *
 * 단계:
 *  1) CLI (`ParserParams` — 플래그는 표 한 줄씩)
 *  2) 설정(`ParserConfig`)
 *  3) builtins-gen 전용 모드면 ReflectBuiltins.gen.cpp 를 쓰고 끝
 *  4) 컴파일된 내장 표(`ReflectBuiltins.xxx`)로 이름 · 컨테이너 표를 짓는다. 애노테이션 키 표도 파서에 컴파일되어 있다(`PredefinedAnnotationField.xxx`)
 *  5) `ReflectionPipeline` — 증분 판정 → 키워드 거르기 → 파싱 · 수집 → 코드젠 → FlagOps 우산
 */
int32 main( int32 argc, utf8* argv[] )
{
    // 단계 시간 로그(`ReflectionParser.PhaseTime`)의 setup 과 끝 로그의 전체 시간은 프로세스 시작부터 잰다(실행마다 치르는 비용이다).
    const sw::Stopwatch timer;
    sw::ProcessRoots::declareToolSourceRoot( SW_TOOL_SOURCE_ROOT ); // 로거가 루트 표를 세우기 전이어야 한다
    // Core STATIC 을 링크하므로 보고기의 정적 등록 목적 파일이 빠질 수 있다 — 직접 건다.
    sw::DataRaceReporter::install();
    const sw::ScopedLogger loggerScope;

    sw::ParserParams params;
    if ( params.parse( argc, argv ) == false )
    {
        sw::ParserParams::printUsage();
        return 1;
    }
    if ( params._bHelp )
    {
        sw::ParserParams::printUsage();
        return 0;
    }

    // 파서 한 번 실행이 쓰는 설정과 표들이다. 여기가 소유자고, 아래로는 읽기만 하게 내려 준다.
    sw::ParserSession session;
    session._bModuleLocal = params._bModuleLocal;

    // ReflectBuiltins.gen.cpp 전용 모드 — clang 을 부르지 않아 설정을 읽지 않는다.
    if ( params.isBuiltinsGenMode() )
        return sw::writeReflectBuiltinsGen( params ) ? 0 : 1;

    if ( session._config.load( params._configPath, params._listTargetArgument, params._listTargetOption ) == false )
        return 1;
    session.loadReflectBuiltins();

    sw::ReflectionPipeline pipeline( params, session );
    const int32            errorCount = pipeline.run( timer.getElapsed() );

    const float32 elapsedMs = static_cast<float32>( timer.getElapsed().toSeconds() * static_cast<float64>( sw::constant::time::kMillisecondsPerSecond ) );
    if ( errorCount == 0 )
        SW_LOG_INFO_ID( "ReflectionParser.DoneMsAllFiles", "Done in %# ms. All files processed successfully.", elapsedMs );
    else
        SW_LOG_ERROR_ID( "ReflectionParser.DoneMsError", "Done in %# ms with %# error(s).", elapsedMs, errorCount );
    return errorCount == 0 ? 0 : 1;
}
