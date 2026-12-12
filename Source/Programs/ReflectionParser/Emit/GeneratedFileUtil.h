/**
 * @file GeneratedFileUtil.h
 * @brief 입력 하나가 만드는 산출물(.gen.cpp · .gen.h · .gen.meta.cpp 또는 .cpp.gen.inl · 스탬프)의 경로 · 쓰기 · 증분 판정입니다.
 * @details "내용이 같으면 쓰지 않기"(.gen.cpp · .gen.h · FlagOps 우산)와 스탬프 읽기 · 쓰기(증분 판정 · 이름 충돌 검사 · 대상 목록)가
 *          여기 한 벌입니다. 입력 하나에 대해 알아야 할 사실(원본 경로 · 타입 · Flags 여부)은 스탬프에 적고, 생성 글을 다시 읽어 추측하지 않습니다.
 */
#pragma once
#include "Core/Concurrency/mutex.h"
#include "Core/CoreMinimal.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    struct ParserConfig;
    struct ParserParams;

    /**
     * @brief 입력 하나의 산출물 경로입니다.
     * @details 헤더 입력은 `.gen.cpp` · `.gen.h` · `.gen.meta.cpp` 셋을 낸다. .cpp 입력은 그 .cpp 끝에서 include 하는 `<이름>.cpp.gen.inl` 하나다.
     *          다른 TU 는 .cpp 안의 형식을 못 보므로 등록 코드와 에디터 메타데이터를 따로 짓는 단위로 낼 수 없다(`isInline`).
     */
    struct GeneratedPaths
    {
        AbsolutePath _cppPath;            ///< 헤더 입력은 `<이름>.gen.cpp`, .cpp 입력은 `<이름>.cpp.gen.inl`
        AbsolutePath _headerPath;         ///< 헤더 입력만 있다(ENUM(Flags) 트레이트)
        AbsolutePath _editorMetadataPath; ///< 헤더 입력만 있다. 개발 전용 단위(`<이름>.gen.meta.cpp` — 에디터 메타데이터)라 배포 구성은 짓지 않는다
        /**
         * @brief 마지막으로 성공한 생성의 시각을 담는 빈 파일(`<.gen.cpp>.stamp`)입니다.
         * @details 산출물은 내용이 같으면 다시 쓰지 않습니다 — 쓰면 그 파일을 include 하는 TU 가 전부 다시 컴파일됩니다. 그래서
         *          산출물의 시각은 "마지막 생성" 이 아니라 "내용이 마지막으로 바뀐 때" 이고, 그것으로 최신인지 물으면
         *          파서 · 템플릿 · 설정을 고친 뒤로 모든 파서 실행이 내용이 안 바뀐 헤더를 매번 다시 파싱합니다(실측: 아무것도
         *          안 바뀐 Engine 재실행이 Debug 에서 2.2 초). 스탬프 이름은 CMake 의 `ReflectBuiltins.gen.cpp.stamp` 와 같은 규칙입니다.
         */
        AbsolutePath _manifestPath;

        /** @brief 출력 디렉터리 + 입력의 파일 이름으로 산출물 경로를 만듭니다. `.cpp` 입력은 inl 하나(`isInline`)입니다. */
        static GeneratedPaths make( const AbsolutePath& outputDir, const AbsolutePath& inputFile );

        /** @brief .cpp 입력이면 true 입니다. 산출물은 `_cppPath`(그 .cpp 가 include 하는 inl) 하나뿐이다. */
        bool isInline() const { return _headerPath.empty(); }
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 산출물이 기대는 파일 하나 — 입력이 include 한 헤더와 그것을 본 쓰기 시각입니다(스탬프의 `dep <시각> <경로>` 줄).
     * @details 산출물은 입력 헤더만이 아니라 그 헤더가 include 한 헤더에도 기댄다 — `PROPERTY() ScoreList _scores;` 의 컨테이너 종류는 다른 헤더의
     *          `using ScoreList = …` 가 정한다. 이것을 적지 않으면 그 헤더가 바뀌어도 ninja 도 파서도 다시 돌지 않아 생성 코드가 옛 컨테이너
     *          래퍼로 직렬화한다.
     */
    struct ManifestDependency
    {
        AbsolutePath _path;      /**< 절대 경로(슬래시) */
        uint64       _writeTime; /**< 본 쓰기 시각. 이번 실행이 시작된 뒤에 바뀐 것은 0 — 다음 실행이 다시 본다 */
    };

    /**
     * @brief 입력 하나의 스탬프(`<.gen.cpp>.stamp`) 한 장 - 마지막으로 성공한 생성이 그 입력에 대해 안 사실입니다.
     * @details 줄 꼴: 첫 줄 원본 경로, `input <시각>`, `args <해시>`(산출물을 정하는 명령줄 — 필수, `IncrementalCheck::makeArgsHash`), `flags`(ENUM(Flags) 가 있으면), `type <FQN>`(타입 · 열거형마다), `schema <FQN> | <정규 문자열 또는 이유>`(타입마다), `pathfield <이름>\t<대상>`(경로 칸마다), `dep <시각> <경로>`.
     *          FlagOps 우산 · `ReflectedTypes.list` · `LayoutSchemas.gen.txt` 는 이 사실만 읽는다 - 생성 글에서 표식 글자를 찾지 않는다.
     *          스탬프가 없으면 산출물은 자리 표시자다(CMake 가 자리 표시자를 심을 때 스탬프를 지운다).
     */
    struct GeneratedManifest
    {
        AbsolutePath               _sourcePath;
        vector<string>             _listTypeFqn;
        vector<string>             _listLayoutSchema; ///< 레이아웃 스키마 판정 줄(`LayoutSchemaGenerator::makeSchemaLine`)
        vector<string>             _listAssetField;   ///< 경로 칸 줄 `<이름>\t<대상>\t<쓰임>`(`AssetReferenceFields.list`). 대상을 모르면 `-`, 쓰임은 `read` · `write` 다
        vector<ManifestDependency> _listDependency;
        uint64                     _inputWriteTime{ 0 };
        uint64                     _argsHash{ 0 }; ///< 산출물을 정한 명령줄의 해시. 다르면 최신이 아니다(UBT 가 UHT 매니페스트 변경으로 무효화하는 자리)
        bool                       _bHasBitFlagEnum{ false };

        /**
         * @brief 스탬프를 씁니다(위 줄 꼴).
         * @details `_inputWriteTime` 은 파싱하려고 읽기 전에 측정한 입력의 쓰기 시각입니다. 다음 실행은 이 값이 지금 시각과 같을 때만 최신으로
         *          봅니다(`IncrementalCheck::isUpToDate`). 스탬프 파일의 시각(= 다 쓴 때)이 입력보다 새로운지만 보면 파싱하는 동안 저장한
         *          편집이 "스탬프보다 오래됐다" 며 다음 실행에서도 무시된다 — 그 헤더를 다시 저장할 때까지.
         */
        [[nodiscard]] bool write( const AbsolutePath& manifestPath ) const;

        /** @brief 스탬프를 읽습니다. 없거나 시각 · 명령줄 해시가 없는 꼴(옛 판)이면 false 입니다(그 입력은 아직 생성되지 않았다 — 다시 만든다). */
        [[nodiscard]] static bool read( const AbsolutePath& manifestPath, GeneratedManifest& outManifest );
    };
} // namespace sw

namespace sw
{
    struct GeneratedFileUtil
    {
        /**
         * @brief 내용이 다를 때만 씁니다. 디렉터리가 없으면 만듭니다.
         * @details 같은 내용을 다시 쓰면 시각만 바뀌어, 그 파일을 include 하는 번역 단위가 모두 다시 컴파일됩니다.
         */
        [[nodiscard]] static bool writeIfChanged( const AbsolutePath& path, const string_view content );
        /** @brief 줄마다 `\n` 을 붙여 이은 글을 씁니다(목록 파일 셋이 같은 꼴이다). 내용 형식만 다른 쓰기라 이름을 나누지 않고 오버로드로 둔다(`FileUtil::writeFile` 의 글 · 바이트와 같은 규칙). */
        [[nodiscard]] static bool writeIfChanged( const AbsolutePath& path, const vector<string>& listLine );

        /**
         * @brief 이번 실행의 시작을 출력 폴더의 표식 파일(`ReflectionParser.run`)에 적고 그 쓰기 시각을 돌려줍니다.
         * @details 의존의 시각은 파싱한 뒤에야 측정할 수 있다(무엇을 include 했는지 그때 안다). 그 사이에 저장한 편집을 놓치지 않으려고, 이 시각
         *          이후에 바뀐 의존은 0 으로 적는다 — 다음 실행이 다시 파싱한다. 파일 시각과 같은 시계 · 단위라 비교가 맞다.
         */
        static uint64 markRunStart( const AbsolutePath& outputDir );

        /** @brief 파일의 마지막 쓰기 시각(플랫폼 단위 그대로)입니다. 없으면 0 입니다. 스탬프에 적는 값과 같은 단위입니다. */
        static uint64 getWriteTime( const AbsolutePath& path );
    };
} // namespace sw

namespace sw
{
    /**
     * @class IncrementalCheck
     * @brief "이 입력의 산출물은 최신인가" 를 답합니다. 도구 쪽 시각은 시작할 때 한 번만 측정합니다.
     * @details 도구도 입력입니다. 산출물의 모양은 입력 헤더만이 아니라 파서 실행 파일 · builtins · 철자 표 · 템플릿 ·
     *          설정 파일이 함께 정합니다. 그중 가장 새것보다 스탬프가 오래됐으면 다시 만듭니다. 명령줄도 입력입니다 — `--module` · `--target-arg`(`-D…`) ·
     *          `--include` 를 바꾸면 파일 시각은 그대로라 시각만 보면 옛 산출물이 남는다. 그래서 스탬프의 명령줄 해시가 이번 실행의 것과 같아야 최신이다.
     */
    class IncrementalCheck
    {
    public:
        /** @param libclangVersion libclang 판 글(`clang_getClangVersion`). Emit 층은 libclang 을 몰라 부르는 쪽이 읽어 넘긴다. */
        IncrementalCheck( const ParserParams& params, const ParserConfig& config, string_view libclangVersion );

        /**
         * @brief 스탬프가 있고(없으면 자리 표시자) 입력 · 도구보다 새로우며, 스탬프의 원본 경로 · 명령줄 해시가 이번 실행과 같으면 true
         * @param pManifest 부르는 쪽이 읽은 그 입력의 스탬프(`GeneratedManifest::read`). 읽지 못했으면 nullptr — 스탬프는 입력마다 한 번만 읽는다.
         */
        bool isUpToDate( const AbsolutePath& inputFile, const GeneratedPaths& paths, const GeneratedManifest* pManifest ) const;

        /** @brief 이번 실행의 명령줄 해시입니다. 스탬프를 쓰는 쪽이 `GeneratedManifest::_argsHash` 에 적는다. */
        uint64 getArgsHash() const { return _argsHash; }

        /** @brief 산출물을 정하는 명령줄(입력 목록 · 출력 폴더 · `--dump` · `--depfile` 을 뺀 모두)과 libclang 판(`clang_getClangVersion`)의 해시입니다. 순서도 본다(`--include` 순서는 찾는 순서다). */
        static uint64 makeArgsHash( const ParserParams& params, string_view libclangVersion );

        /**
         * @brief 의존 파일의 쓰기 시각입니다(없으면 0). 경로마다 한 실행에 한 번만 stat 한다. 증분 판정과 파싱 워커들이 함께 부른다.
         * @details 없는 파일(0)은 캐시하지 않는다. 실행 중에 생긴 헤더를 의존에서 빠뜨리지 않으려는 것이다. 캐시한 시각이 그 뒤 편집보다 오래돼도
         *          스탬프에 적힌 시각이 다음 실행의 시각과 달라 다시 파싱하므로 놓치는 편집은 없다(Bazel · UBT 의 실행 단위 파일 상태 캐시와 같은 자리).
         */
        uint64 getDependencyWriteTime( const AbsolutePath& path ) const;

    private:
        uint64 _newestToolWriteTime;
        uint64 _argsHash;
        /** @brief `_mapDependencyWriteTime` 을 지킨다. stat 은 잠금 밖에서 한다(워커가 stat 을 줄 서서 기다리지 않게). */
        mutable mutex _dependencyTimeMutex;
        /** @brief 의존 파일의 쓰기 시각 캐시(한 실행 안에서만). */
        mutable unordered_map<string, uint64> _mapDependencyWriteTime;
    };
} // namespace sw
