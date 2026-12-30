/**
 * @file ReflectionPipeline.h
 * @brief 입력 헤더 목록 → 산출물까지, 파서 실행 한 번의 흐름입니다.
 * @details 증분 판정 → 키워드 거르기 → 파싱 · 수집 → 코드젠 · 쓰기 → FlagOps 우산. CLI(`ParserParams`) · 증분 판정(`IncrementalCheck`)은
 *          따로 있어 어느 하나만 다시 쓸 수 있습니다.
 */
#pragma once
#include "Core/Concurrency/mutex.h"
#include "Core/CoreMinimal.h"
#include "Core/Diagnostics/PhaseTimings.h"

#include "Programs/ReflectionParser/Emit/GeneratedFileUtil.h"

namespace sw
{
    struct ParsedHeader;
    struct ParserParams;
    struct ParserSession;

    /** @brief 파서 실행의 단계 이름입니다(단계별 시간 로그 `ReflectionParser.PhaseTime`, `PhaseTimings` 의 단계). */
    namespace parsephase
    {
        inline constexpr const utf8* kSetup = "setup"; ///< 명령줄 · 설정 · 표 · 템플릿 읽기와 도구 시각 측정(파이프라인을 세우기까지, `main` 이 잰다)
        inline constexpr const utf8* kCheck = "check"; ///< 입력마다 증분 판정 · 내용 읽기 · 키워드 거르기
        inline constexpr const utf8* kPCH   = "pch";   ///< 모듈 공통 앞부분(`pch.h`)의 PCH 굽기나 열기. 스스로 구우면 헤더 묶음의 파싱과 겹쳐 돈다
        inline constexpr const utf8* kParse = "parse"; ///< clang 이 번역 단위를 만든다(공통 include 가 거의 전부)
        inline constexpr const utf8* kVisit = "visit"; ///< AST 를 돌며 리플렉션 사실을 모은다
        inline constexpr const utf8* kEmit  = "emit";  ///< 코드젠 · 산출물 쓰기 · 스탬프
        inline constexpr const utf8* kLists = "lists"; ///< 대상 전체의 목록(FlagOps 우산 · 형식 · 경로 칸 · 스키마 결합형 · depfile)
    } // namespace parsephase

    class ReflectionPipeline
    {
    public:
        ReflectionPipeline( const ParserParams& params, const ParserSession& session );

        /**
         * @brief 입력을 모두 처리하고 FlagOps 우산을 씁니다.
         * @param setupSeconds 프로세스 시작부터 이 파이프라인을 세우기까지 걸린 시간(단계 시간 로그의 `setup`)
         * @return 실패한 수(우산 쓰기 실패 포함). 0 이면 성공입니다.
         */
        int32 run( Duration setupSeconds );

        /**
         * @brief `--bake-pch` 모드 — `pch.h` 를 출력 폴더의 `ReflectionParser.pch` 로 굽고, 그것이 include 한 헤더를 `--depfile` 에 씁니다.
         * @details 정의가 같은 타깃(키트) 여럿이 `--shared-pch` 로 읽는다. 타깃마다 같은 공통 앞부분을 다시 파싱하지 않는다(언리얼 UBT 의 SharedPCH 자리). 최신인지는 빌드 체계가 depfile 로 정한다.
         * @return 실패하면 1, 성공이면 0 입니다.
         */
        int32 bakeSharedPCH( Duration setupSeconds );

    private:
        struct InputRecord;

        struct PendingInput;

        struct ModulePCH;

        struct ParseQueue;

        /**
         * @brief 파싱할 입력을 모두 처리하고 실패한 수를 돌려줍니다. 헤더 묶음 하나와 .cpp 들이 워커에서 함께 돕니다.
         * @details PCH 를 스스로 구울 때는 헤더 묶음을 PCH 없이 먼저 띄우고 그동안 굽는다. 기다렸다 읽으면 굽는 시간만큼 가장 긴 번역 단위가 늦게 출발한다.
         */
        int32 parseInputs( const vector<PendingInput>& listPendingHeader, const vector<PendingInput>& listPendingSource ) const;
        /**
         * @brief 헤더 입력들을 처리합니다(워커에서 돈다). 둘 이상이거나 PCH 를 쓰면 한 번역 단위로 묶고, 묶음이 깨지면 하나씩(PCH 없이) @p inoutQueue 에 넣습니다.
         * @param pPCH 함께 읽을 PCH(없으면 nullptr)
         */
        void parseHeaders( const vector<PendingInput>& listPending, const ModulePCH* pPCH, ParseQueue& inoutQueue ) const;
        /**
         * @brief 헤더 여럿을 한 번역 단위로 파싱해 헤더마다 코드젠합니다.
         * @param pPCH 함께 읽을 PCH(없으면 nullptr). 있으면 입력 헤더를 내용으로 넘기지 않고 디스크에서 읽는다(PCH 안의 파일을 덮으면 clang 이 거절한다)
         * @param outErrorCount 수집 · 코드젠에 실패한 헤더 수
         * @return clang 이 묶음을 파싱하지 못했거나 입력 헤더가 PCH 안에 있으면 false(PCH 없이, 그래도 안 되면 헤더마다 다시 해 본다)
         */
        [[nodiscard]] bool parseBatch( const vector<PendingInput>& listPending, const ModulePCH* pPCH, int32& outErrorCount ) const;
        /** @brief 입력 하나를 주 파일로 파싱 · 수집 · 코드젠합니다. @p pPCH 는 .cpp 입력만 받는다(헤더를 주 파일로 읽으면 PCH 안의 같은 헤더와 겹친다). */
        [[nodiscard]] bool parseAndGenerate( const PendingInput& pending, const ModulePCH* pPCH ) const;
        /** @brief 입력마다 번역 단위 하나로 파싱하는 태스크를 @p inoutQueue 에 넣습니다. */
        void submitEach( const vector<PendingInput>& listPending, const ModulePCH* pPCH, ParseQueue& inoutQueue ) const;
        /** @brief `pch.h` 를 출력 폴더에 PCH 로 굽고 그것이 include 한 프로젝트 헤더를 모읍니다. 굽지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool bakePCH( AbsolutePath& outPCHPath, vector<ManifestDependency>& outListDependency ) const;
        /** @brief 이 실행의 번역 단위가 읽을 PCH 를 마련합니다. `--shared-pch` 면 그 파일을 쓰고, 아니면 굽습니다. 실패하면 오류를 남기고 false 입니다(PCH 없이 다시 하지 않는다 — .cpp 입력도 같은 `pch.h` 로 시작한다). */
        [[nodiscard]] bool openModulePCH( ModulePCH& outPCH ) const;
        /**
         * @brief 모은 것을 산출물로 씁니다 — 이름 충돌 검사 → 내용이 다를 때만 쓰기 → 스탬프.
         * @param inputWriteTime 읽기 전에 측정한 입력 시각.
         * @param listSharedDependency 다른 입력과 함께 쓰는 의존 목록의 해시(`SharedDependencyStore`).
         * @param listDependency 공유 목록에 없는 이 입력만의 의존(그 번역 단위가 include 한 프로젝트 헤더).
         */
        [[nodiscard]] bool writeOutputs( InputRecord& record, const ParsedHeader& parsed, uint64 inputWriteTime, const vector<uint64>& listSharedDependency,
                                         const vector<ManifestDependency>& listDependency ) const;
        /** @brief 이번 실행 뒤 아무 스탬프도 가리키지 않는 공유 의존 목록을 지웁니다. */
        void removeUnreferencedDependencyLists( const vector<InputRecord>& listInput ) const;
        /**
         * @brief `--depfile` 이 있으면 모든 입력의 산출물을 목표로, 스탬프들의 의존을 합친 것을 Makefile 꼴로 씁니다. 실행마다 씁니다.
         * @details ninja 는 이 파일로 "반사되지 않은 헤더가 바뀌면 이 단계를 다시 돌린다" 를 안다. 빠지면 단계가 늘 더럽다고 보거나(파일 없음)
         *          옛 의존으로 판단한다 — 그래서 모두 최신인 실행도 스탬프에서 모아 쓴다.
         */
        [[nodiscard]] bool writeDepfile( const vector<InputRecord>& listInput ) const;
        /** @brief 목표 · 의존 목록을 `--depfile` 에 Makefile 꼴로 씁니다(의존은 정렬하고 겹친 것을 뺀다). `--depfile` 이 없으면 아무것도 하지 않습니다. */
        [[nodiscard]] bool writeDepfile( const vector<string>& listTarget, vector<string> listDependency ) const;
        /** @brief 입력들의 ENUM(Flags) 트레이트를 담은 우산(FlagOps.gen.h)을 씁니다. */
        [[nodiscard]] bool writeFlagOpsUmbrella( const vector<InputRecord>& listInput ) const;
        /**
         * @brief 대상의 타입 · 열거형을 `<정규 이름>\t<모듈>` 줄로 `ReflectedTypes.list` 에 씁니다(정렬, 내용이 같으면 쓰지 않음).
         * @details 타입이 어느 모듈인지를 아는 곳은 CMake(`--module`) 하나다 - 콘텐츠 검사(`Scripts/assets/pack_files.py`)가 이 목록을 읽는다.
         */
        [[nodiscard]] bool writeReflectedTypesList( const vector<InputRecord>& listInput ) const;
        /**
         * @brief 대상의 경로 칸(`AssetRef<T>` · `DataPath`)을 `<이름>\t<대상>\t<쓰임>` 줄로 `AssetReferenceFields.list` 에 씁니다(정렬, 내용이 같으면 쓰지 않음).
         * @details 끊어진 경로 검사 · 옮기기 도구가 어느 칸이 경로인지 아는 근거다. 손으로 맞추던 이름 표를 대신한다(`Scripts/generators/build_steps.py` 가 모은다).
         */
        [[nodiscard]] bool writeAssetFieldList( const vector<InputRecord>& listInput ) const;
        /**
         * @brief 단계마다 걸린 시간을 로그 `ReflectionParser.PhaseTime` 한 줄로 남깁니다. 파싱한 입력이 없는 실행도 남긴다(모두 최신인 실행의 비용도 잰다).
         * @details 재는 장치만이다 — 통합이 Release 빌드 로그에서 최적화마다 단계별로 견준다. parse · visit · emit 은 워커 시간을 더한 값이라
         *          병렬로 돌면 벽시계 합(`total`)보다 클 수 있다.
         */
        void logPhaseTimes( size_t parsedCount, float64 totalSeconds ) const;
        /** @brief @p pPhaseName(`parsephase`) 단계에 걸린 시간을 더합니다(워커가 함께 부른다). */
        void addPhaseTime( const utf8* pPhaseName, Duration elapsed ) const;
        /** @brief 대상의 `.gen.cpp` 들에서 스키마 결합형 정규 문자열 줄을 모아 `LayoutSchemas.gen.txt` 를 씁니다. */
        [[nodiscard]] bool writeLayoutSchemaList( const vector<InputRecord>& listInput ) const;

    private:
        const ParserParams*   _pParams;
        const ParserSession*  _pSession;
        SharedDependencyStore _sharedDependency; ///< 묶음 · PCH 의 의존 목록. `_incrementalCheck` 가 가리켜 먼저 만든다
        IncrementalCheck      _incrementalCheck;
        uint64                _runStartTime;    ///< 이번 실행의 시작(중간 폴더 표식 파일의 시각) — 그 뒤에 바뀐 의존은 0 으로 적는다
        vector<string>        _listIncludePath; ///< 출력 디렉터리가 맨 앞이다(생성 헤더를 include 하는 원본이 있다)
        mutable mutex         _phaseMutex;      ///< 워커가 함께 더하는 `_phaseTimings` 를 지킨다
        mutable PhaseTimings  _phaseTimings;    ///< 단계마다 걸린 시간의 합입니다
    };
} // namespace sw
