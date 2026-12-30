/**
 * @file GeneratedFileUtil.h
 * @brief 입력 하나가 만드는 산출물(.gen.cpp · .gen.meta.cpp 또는 .cpp.gen.inl · 스탬프)의 경로 · 쓰기 · 증분 판정, 그리고 생성 글을 내는 `CodeEmit` 입니다.
 * @details "내용이 같으면 쓰지 않기"(.gen.cpp · FlagOps 우산)와 스탬프 읽기 · 쓰기(증분 판정 · 이름 충돌 검사 · 대상 목록)가
 *          여기 한 벌입니다. 입력 하나에 대해 알아야 할 사실(원본 경로 · 타입 · Flags 여부)은 스탬프에 적고, 생성 글을 다시 읽어 추측하지 않습니다.
 */
#pragma once
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_set.h"
#include "Core/CoreMinimal.h"
#include "Core/Path/AbsolutePath.h"

namespace sw
{
    using CodeEmitBuffer = StringBuilder<constant::buffer::kMax8192>;

    // ------------------------------------------------------------------------------
    // 1) emit — 들여쓰기·한 줄 서식 (.gen.cpp)
    // ------------------------------------------------------------------------------
    /**
     * @class CodeEmit
     * @brief CodeEmitBuffer 위에 들여쓰기·서식을 얇게 감쌉니다. 제어 흐름은 C++에 둡니다.
     */
    class CodeEmit
    {
    public:
        /** @brief 출력 버퍼를 받아 이미터를 구성합니다. */
        explicit CodeEmit( CodeEmitBuffer& outBuffer ) noexcept;

        /** @brief 들여쓰기 단계를 올립니다. */
        CodeEmit& push( int32 levels = 1 );
        /** @brief 들여쓰기 단계를 내립니다. */
        CodeEmit& pop( int32 levels = 1 );
        // ------------------------------------------------------------------------------
        // 2) emit — 줄
        // ------------------------------------------------------------------------------
        /** @brief 빈 줄을 출력합니다. */
        CodeEmit& blank();

        /** @brief 들여쓰기 후 한 줄을 출력합니다. */
        CodeEmit& line( const string_view text );

        /** @brief 들여쓰기 후 서식 문자열을 한 줄로 출력합니다. */
        template <typename... Args>
        CodeEmit& linef( const string_view format, const Args&... args )
        {
            writeIndent();
            _out.appendFormat( format, args... );
            _out.append( '\n' );
            return *this;
        }

        // ------------------------------------------------------------------------------
        // 3) emit — 따옴표 / 이스케이프
        // ------------------------------------------------------------------------------
        /** @brief 이스케이프된 C++ 문자열 리터럴 `"..."` 을 만듭니다. */
        static string quoted( const string_view value );

        /** @brief 빈 글이면 `nullptr`, 아니면 `quoted` 입니다(적지 않은 선택 글 칸을 서술자에 넣는 꼴). */
        static string quotedOrNull( const string_view value ) { return value.empty() ? string( "nullptr" ) : quoted( value ); }

        // ------------------------------------------------------------------------------
        // 4) emit — C++ 식 조각(실수 리터럴 · 플래그 OR 식 · 집합체 칸 · 글 표)
        // ------------------------------------------------------------------------------
        /**
         * @brief 범위 경계 하나를 float32 글(`1.5f`)로 냅니다. 등록 단위의 허용 범위와 개발 전용 단위의 슬라이더 범위가 함께 쓴다.
         * @details 접미사 f 가 없으면 `0.100000` 은 double 이라, float32 멤버에 넣을 때 정밀도 손실 경고가 생성된 파일마다 난다.
         *          경계는 float32 가 되돌아오는 자릿수(9)로 낸다. 6 자리로 자르면 `Max = 6.2831853` 이 6.283185f 가 되어 2π 를 담은 값이 범위 밖이 된다.
         */
        static string floatLiteral( const float32 value );

        /** @brief float32 가 되돌아오는 자릿수(9)의 수 글(`1.5`)입니다. 레이아웃 스키마의 정규 문자열과 `floatLiteral` 이 같은 글을 쓴다. */
        static string floatText( const float64 value );

        /** @brief 이름들로 문자열 리터럴 표 `static constexpr const ::utf8* <이름>[]` 을 씁니다(옛 이름 · 지운 이름). */
        void textTable( const string_view tableName, const vector<string>& listText );

        /** @brief 플래그 이름들을 엔진 깃발 열거의 OR 식(`PropertyMetadataFlag::ReadOnly | …`)으로 만듭니다. 없으면 `<열거>::None` 입니다. */
        static string flagExpr( const vector<string>& listFlag, const utf8* pFlagEnum );

        /** @brief 열거자를 생성 코드의 식(`sw::ContainerCategory::Map`)으로 씁니다. 열거자 글은 그 열거의 `toString` 이 준다(런타임 헤더에 식 변환을 따로 두지 않는다). */
        static string enumeratorExpr( const string_view qualifiedEnumName, const string_view enumeratorName );

        /** @brief 집합체 칸(식, 엔진 쪽 기본값) 목록을 초기화 목록 글로 잇습니다. 뒤에서부터 기본값과 같은 칸은 뺀다 — 모두 기본값이면 빈 글입니다. */
        static string cellList( std::initializer_list<pair<string, string_view>> listCell );

        // ------------------------------------------------------------------------------
        // 5) emit — 등록 이름(식별자 · 옛 이름 · 특수화 열쇠)
        // ------------------------------------------------------------------------------
        /** @brief 정규 이름을 C++ 식별자로 안전하게 바꿉니다. */
        static string sanitizeIdentifier( string_view fullyQualifiedName );

        /** @brief 등록할 옛 이름들입니다 — 빈 이름과 지금 이름(@p canonical)은 뺍니다. */
        static vector<string> makeAliasList( const vector<string>& listAlias, const string& canonical );

        /**
         * @brief 서술자 공급자 특수화(`DescProvider<열쇠>`)의 열쇠입니다. 보통 정규 이름이고, 숨은 중첩 형식이면 `DescProviderKey_<ID>` 를 @p outKeyDeclaration 의 전방 선언과 함께 돌려줍니다.
         * @details 이름공간 범위의 특수화 머리 · 등록 변수는 바깥 형식의 friend 가 아니라 private 이름을 쓰면 C++17 에서 접근 오류다. 열쇠 구조체로 특수화하면 숨은 이름은
         *          구조체면 `DescProvider` 본문 안(바깥 형식의 `REFLECT_BODY()` 가 주는 template friend)에서, 열거면 `HiddenEnumReveal` 명시적 인스턴스화에서만 쓰인다.
         *          @p bEnum 이면 열쇠에 `revealHiddenEnum` friend 를 선언한다.
         */
        static string makeDescProviderKey( bool bHidden, bool bEnum, const string& typeIdentifier, const string& fullyQualifiedName, string& outKeyDeclaration );

    private:
        /** @brief 현재 들여쓰기만큼 탭을 출력합니다. */
        void writeIndent();

    private:
        CodeEmitBuffer& _out;
        uint8           _indent;
    };

    // ------------------------------------------------------------------------------
    // emit — 코드 생성 지시문 및 주석
    // ------------------------------------------------------------------------------
    namespace emitdirective
    {
        inline constexpr const utf8* kPragmaOnce    = "#pragma once";
        inline constexpr const utf8* kIfndefParser  = "#if !defined(__REFLECT_PARSER__)";
        inline constexpr const utf8* kEndif         = "#endif";
        inline constexpr const utf8* kIfNotShipping = "#if !defined( SW_SHIPPING )"; ///< 개발 구성에만 드는 생성 글(에디터 메타데이터 · 개발 구성 칸)
        inline constexpr const utf8* kNoEnumFlags   = "// no ENUM(Flags) in this target";
        // 생성 코드의 공통 머리다. Foundation 몫은 늘, Engine 몫(고정 배치 · 서술자 바탕)은 Engine 이상에서 짓는 산출물만 넣는다. 월드의 헤더는 컴포넌트가 있는 산출물만 넣는다.
        inline constexpr const utf8* kFoundationIncludeLine = "#include \"Foundation/Reflection/GeneratedCodeFoundationIncludes.h\"\n";
        inline constexpr const utf8* kEngineIncludeLine     = "#include \"Engine/Data/Serialization/Layout/GeneratedCodeIncludes.h\"\n";
        /** @brief 생성 등록기를 담는 이름 공간 — C++ 만 아는 계약이라 설정에 두지 않는다. */
        inline constexpr const utf8* kGeneratedNsOpen  = "namespace sw::generated\n{\n";
        inline constexpr const utf8* kGeneratedNsClose = "} // namespace sw::generated\n\n";
    } // namespace emitdirective
} // namespace sw

namespace sw
{
    struct ParserConfig;
    struct ParserParams;

    /**
     * @brief 입력 하나의 산출물 경로입니다.
     * @details 헤더 입력은 `.gen.cpp` · `.gen.meta.cpp` 둘을 낸다(ENUM(Flags) 트레이트는 우산 `FlagOps.gen.h` 가 모아 든다). .cpp 입력은 그 .cpp 끝에서 include 하는 `<이름>.cpp.gen.inl` 하나다.
     *          다른 TU 는 .cpp 안의 형식을 못 보므로 등록 코드와 에디터 메타데이터를 따로 짓는 단위로 낼 수 없다(`isInline`).
     */
    struct GeneratedPaths
    {
        AbsolutePath _cppPath;            ///< 헤더 입력은 `<이름>.gen.cpp`, .cpp 입력은 `<이름>.cpp.gen.inl`
        AbsolutePath _editorMetadataPath; ///< 헤더 입력만 있다. 개발 전용 단위(`<이름>.gen.meta.cpp` — 에디터 메타데이터)라 배포 구성은 짓지 않는다
        /**
         * @brief 마지막으로 성공한 생성의 시각을 담는 빈 파일(`<.gen.cpp>.stamp`)입니다.
         * @details 산출물은 내용이 같으면 다시 쓰지 않습니다 — 쓰면 그 파일을 include 하는 TU 가 전부 다시 컴파일됩니다. 그래서
         *          산출물의 시각은 "마지막 생성" 이 아니라 "내용이 마지막으로 바뀐 때" 이고, 그것으로 최신인지 물으면
         *          파서 · 템플릿 · 설정을 고친 뒤로 모든 파서 실행이 내용이 안 바뀐 헤더를 매번 다시 파싱합니다(실측: 아무것도
         *          안 바뀐 Engine 재실행이 Debug 에서 2.2 초). 스탬프 이름은 CMake 의 `ReflectBuiltins.gen.cpp.stamp` 와 같은 규칙입니다.
         */
        AbsolutePath _manifestPath;

        /** @brief 입력의 파일 이름으로 산출물(@p outputDir)과 스탬프(@p intermediateDir) 경로를 만듭니다. `.cpp` 입력은 inl 하나(`isInline`)입니다. */
        static GeneratedPaths make( const AbsolutePath& outputDir, const AbsolutePath& intermediateDir, const AbsolutePath& inputFile );

        /** @brief .cpp 입력이면 true 입니다. 산출물은 `_cppPath`(그 .cpp 가 include 하는 inl) 하나뿐이다. */
        bool isInline() const { return _editorMetadataPath.empty(); }
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 산출물이 기대는 파일 하나 — 입력이 include 한 헤더와 그것을 본 쓰기 시각입니다(스탬프와 공유 의존 목록의 `dep <시각> <경로>` 줄).
     * @details 산출물은 입력 헤더만이 아니라 그 헤더가 include 한 헤더에도 기댄다 — `PROPERTY() ScoreList _listScore;` 의 컨테이너 종류는 다른 헤더의
     *          `using ScoreList = …` 가 정한다. 이것을 적지 않으면 그 헤더가 바뀌어도 ninja 도 파서도 다시 돌지 않아 생성 코드가 옛 컨테이너
     *          래퍼로 직렬화한다.
     */
    struct ManifestDependency
    {
        AbsolutePath _path;           /**< 절대 경로(슬래시) */
        uint64       _writeTime{ 0 }; /**< 본 쓰기 시각. 이번 실행이 시작된 뒤에 바뀐 것은 0 — 다음 실행이 다시 본다 */
    };

    /**
     * @brief 입력 하나의 스탬프(`<.gen.cpp>.stamp`) 한 장 - 마지막으로 성공한 생성이 그 입력에 대해 안 사실입니다.
     * @details 줄 꼴: 첫 줄 원본 경로, `input <시각>`, `args <해시>`(산출물을 정하는 명령줄 — 필수, `IncrementalCheck::makeArgsHash`), `flagenum <기반 타입>\t<정규 이름>`(비트 연산자를 켜는 ENUM(Flags) 마다), `type <정규 이름>\t<등록 이름>`(타입 · 열거형마다), `schema <정규 이름> | <정규 문자열 또는 이유>`(타입마다), `pathfield <이름>\t<대상>`(경로 칸마다), `deps <해시>`(함께 쓰는 의존 목록마다, `SharedDependencyStore`), `dep <시각> <경로>`(이 입력만의 의존마다).
     *          FlagOps 우산 · `ReflectedTypes.list` · `LayoutSchemas.gen.txt` 는 이 사실만 읽는다 - 생성 글에서 표식 글자를 찾지 않는다.
     *          스탬프가 없으면 산출물은 자리 표시자다(CMake 가 자리 표시자를 심을 때 스탬프를 지운다).
     */
    struct GeneratedManifest
    {
        AbsolutePath               _sourcePath;
        vector<string>             _listTypeLine;
        vector<string>             _listLayoutSchema;     ///< 레이아웃 스키마 판정 줄(`LayoutSchemaGenerator::makeSchemaLine`)
        vector<string>             _listFlagEnum;         ///< 트레이트를 켤 ENUM(Flags) 줄(`EnumDescGenerator::collectFlagEnums`)
        vector<string>             _listAssetProperty;    ///< 경로 칸 줄 `<이름>\t<대상>\t<쓰임>`(`AssetReferenceFields.list`). 대상을 모르면 `-`, 쓰임은 `read` · `write` 다
        vector<uint64>             _listSharedDependency; ///< 다른 입력과 함께 쓰는 의존 목록의 해시(`SharedDependencyStore`) — 묶음 TU 의 목록과 PCH 의 목록
        vector<ManifestDependency> _listDependency;       ///< 공유 목록에 없는 이 입력만의 의존
        uint64                     _inputWriteTime{ 0 };
        uint64                     _argsHash{ 0 }; ///< 산출물을 정한 명령줄의 해시. 다르면 최신이 아니다(UBT 가 UHT 매니페스트 변경으로 무효화하는 자리)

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
         * @brief 이번 실행의 시작을 중간 폴더의 표식 파일(`ReflectionParser.run`)에 적고 그 쓰기 시각을 돌려줍니다.
         * @details 의존의 시각은 파싱한 뒤에야 측정할 수 있다(무엇을 include 했는지 그때 안다). 그 사이에 저장한 편집을 놓치지 않으려고, 이 시각
         *          이후에 바뀐 의존은 0 으로 적는다 — 다음 실행이 다시 파싱한다. 파일 시각과 같은 시계 · 단위라 비교가 맞다.
         */
        static uint64 markRunStart( const AbsolutePath& intermediateDir );

        /** @brief 파일의 마지막 쓰기 시각(플랫폼 단위 그대로)입니다. 없으면 0 입니다. 스탬프에 적는 값과 같은 단위입니다. */
        static uint64 getWriteTime( const AbsolutePath& path );
    };
} // namespace sw

namespace sw
{
    /**
     * @class SharedDependencyStore
     * @brief 여러 입력이 똑같이 갖는 의존 목록을 중간 폴더에 한 벌씩(`<내용 해시>.deps`) 두고, 스탬프는 그 해시만 적습니다.
     * @details 묶음 TU 의 헤더는 모두 묶음 전체의 의존을 갖는다. 스탬프마다 적으면 Engine 이 92 만 줄(105 MB)이고 실행마다 그것을 모두 읽는다.
     *          이름이 내용의 해시라 목록만 낡을 수 없다 — 없거나 내용이 이름과 다르면 그 목록을 가리키는 입력은 최신이 아니다. 의존이 바뀌면 새 이름의 목록이 생긴다.
     */
    class SharedDependencyStore
    {
    public:
        explicit SharedDependencyStore( const AbsolutePath& intermediateDir );

        /** @brief 목록을 쓰고 그 해시를 돌려줍니다. 쓰지 못하면 오류를 남기고 비었습니다. */
        [[nodiscard]] optional<uint64> write( const vector<ManifestDependency>& listDependency ) const;

        /** @brief 해시가 가리키는 목록입니다. 없거나 내용이 해시와 다르면 nullptr 입니다. 파일은 한 실행에 한 번만 읽습니다. */
        const vector<ManifestDependency>* find( uint64 listHash ) const;

        /** @brief @p uniqueReferencedHash 에 없는 목록 파일을 지웁니다(의존이 바뀌어 아무 스탬프도 가리키지 않게 된 것). */
        void removeUnreferenced( const unordered_set<uint64>& uniqueReferencedHash ) const;

    private:
        /** @brief 목록 파일의 확장자입니다. 파서만 쓰고 읽는다. */
        static constexpr const utf8* kExtension = ".deps";

        AbsolutePath makeListPath( uint64 listHash ) const;

        AbsolutePath _intermediateDir;
        /** @brief `_mapHashToList` 를 지킨다. 헤더 묶음과 PCH 굽기가 함께 쓴다. `find` 가 준 포인터는 파싱이 도는 동안 들고 있지 않는다. */
        mutable mutex _listMutex;
        /** @brief 읽거나 쓴 목록입니다. 읽지 못한 해시는 nullptr 다(다시 읽지 않는다). */
        mutable unordered_map<uint64, unique_ptr<vector<ManifestDependency>>> _mapHashToList;
    };

    /**
     * @class IncrementalCheck
     * @brief "이 입력의 산출물은 최신인가" 를 답합니다. 도구 쪽 시각은 시작할 때 한 번만 측정합니다.
     * @details 도구도 입력입니다. 산출물의 모양은 입력 헤더만이 아니라 파서 실행 파일(내장 표 · 철자 표 · 골격이 들었다) ·
     *          설정 파일이 함께 정합니다. 그중 가장 새것보다 스탬프가 오래됐으면 다시 만듭니다. 명령줄도 입력입니다 — `--module` · `--target-arg`(`-D…`) ·
     *          `--include` 를 바꾸면 파일 시각은 그대로라 시각만 보면 옛 산출물이 남는다. 그래서 스탬프의 명령줄 해시가 이번 실행의 것과 같아야 최신이다.
     */
    class IncrementalCheck
    {
    public:
        /**
         * @param libclangVersion libclang 판 글(`clang_getClangVersion`). Emit 층은 libclang 을 몰라 부르는 쪽이 읽어 넘긴다.
         * @param sharedDependency 스탬프가 해시로 가리키는 의존 목록. 이 객체보다 오래 산다.
         */
        IncrementalCheck( const ParserParams& params, const ParserConfig& config, string_view libclangVersion, const SharedDependencyStore& sharedDependency );

        /**
         * @brief 스탬프가 있고(없으면 자리 표시자) 입력 · 도구보다 새로우며, 스탬프의 원본 경로 · 명령줄 해시가 이번 실행과 같으면 true
         * @param pManifest 부르는 쪽이 읽은 그 입력의 스탬프(`GeneratedManifest::read`). 읽지 못했으면 nullptr — 스탬프는 입력마다 한 번만 읽는다.
         */
        bool isUpToDate( const AbsolutePath& inputFile, const GeneratedPaths& paths, const GeneratedManifest* pManifest ) const;

        /** @brief 이번 실행의 명령줄 해시입니다. 스탬프를 쓰는 쪽이 `GeneratedManifest::_argsHash` 에 적는다. */
        uint64 getArgsHash() const { return _argsHash; }

        /**
         * @brief 의존 파일의 쓰기 시각입니다(없으면 0). 경로마다 한 실행에 한 번만 stat 한다. 증분 판정과 파싱 워커들이 함께 부른다.
         * @details 없는 파일(0)은 캐시하지 않는다. 실행 중에 생긴 헤더를 의존에서 빠뜨리지 않으려는 것이다. 캐시한 시각이 그 뒤 편집보다 오래돼도
         *          스탬프에 적힌 시각이 다음 실행의 시각과 달라 다시 파싱하므로 놓치는 편집은 없다(Bazel · UBT 의 실행 단위 파일 상태 캐시와 같은 자리).
         */
        uint64 getDependencyWriteTime( const AbsolutePath& path ) const;

    private:
        /** @brief 의존이 모두 스탬프에 적힌 시각 그대로면 true 입니다. 없어졌거나(시각 0) 파싱하는 동안 바뀐 것(적힌 시각 0)이 있으면 false 입니다. */
        bool hasSameWriteTimes( const vector<ManifestDependency>& listDependency ) const;

        /** @brief 공유 목록의 의존이 모두 그대로면 true 입니다. 목록마다 한 실행에 한 번만 본다. */
        bool isSharedListUpToDate( uint64 listHash ) const;

        const SharedDependencyStore* _pSharedDependency;
        uint64                       _newestToolWriteTime;
        uint64                       _argsHash;
        /** @brief 공유 목록마다 낸 판정입니다. `isUpToDate` 만 쓴다(판정은 파싱 앞에 한 스레드가 한다). */
        mutable unordered_map<uint64, bool> _mapSharedListToUpToDate;
        /** @brief `_mapDependencyWriteTime` 을 지킨다. stat 은 잠금 밖에서 한다(워커가 stat 을 줄 서서 기다리지 않게). */
        mutable mutex _dependencyTimeMutex;
        /** @brief 의존 파일의 쓰기 시각 캐시(한 실행 안에서만). */
        mutable unordered_map<string, uint64> _mapDependencyWriteTime;
    };
} // namespace sw
