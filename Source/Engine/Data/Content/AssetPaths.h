/**
 * @file AssetPaths.h
 * @brief 엔진, 공통, 게임, 에디터 에셋의 루트 경로를 해석합니다.
 * @note
 *   - 디스크 자리는 `Content/<도메인 폴더>/<종류 폴더>/<나머지>` 하나입니다. 표는 `Config/Build/ContentFolders.json`(생성 헤더 `ContentRoots.gen.h`, 파이썬 `Scripts/common/content_layout.py`)입니다.
 *     - `<도메인>/x` 는 `Content/<도메인>/resource/x`, `dev/<도메인>/x` 는 `Content/<도메인>/dev/x`, `raw/<도메인>/x` 는 `Content/<도메인>/raw/x`, `raw/dev/<도메인>/x` 는 `Content/<도메인>/raw/dev/x`
 *     - `game/x` 는 고른 게임의 `Content/game/<게임>/resource/x`(언리얼 `/Game/` 처럼 id 에 게임 이름이 없다), `dlc/<이름>/x` 는 `Content/game/<게임>/dlc/<이름>/resource/x`
 *   - `Content/` 는 표시와 감시용 최상위일 뿐, findLooseFile 의 검색 루트가 아닙니다.
 *   - 검색 루트는 설정 목록(`EngineConfig._assetSearch._listAssetSearchPriority`)의 도메인 폴더이고, 파일은 항상 이들 아래에 있습니다.
 *   - 키(소문자 정규형)는 두 종류입니다.
 *     - 팩 상대 키: `pipelines/foo.xml`, `shaders/bar.hlsl` 같은 키는 검색 루트를 차례로 봅니다.
 *     - 전역 ID: 도메인으로 시작하는 `engine/...`, `game/...`, `dev/game/...`, `dlc/<이름>/...` 는 그 도메인 루트만 봅니다.
 *   - 없으면 빈 문자열을 반환합니다. Content/ 에 붙여 억지로 성공시키지 않습니다.
 *   - 비교와 맵 키에는 PathUtil::normalizePath(전체 경로)를 씁니다.
 *   - 상태(경로 표 · 검색 우선순위 · 붙인 디스크 도메인 · 해석 캐시)는 이 객체 하나가 가진다 — 프로세스 정적이 아니다. 엔진에서는 콘텐츠 루트 서브시스템
 *     (`ContentRootSubsystem`)이 하나를 소유하고 코어 범위에 걸어, 엔진 코드는 `engine::EngineScopeUtil::getSubsystem<AssetPaths>()`(모듈은 `EditorSubsystem` · `GameInstanceSubsystem` 창구)로 닿는다.
 *     서비스 표가 서기 전의 기동 코드는 그 객체를 참조로 받는다. 도메인을 떼면 `onDiskDomainUnmounted` 를 알리고, 합성 기록(`AssetComposition`, 직렬화 층)은
 *     같은 주인(`ContentRootSubsystem`)이 이 알림에 묶어 그 도메인의 기록을 지운다.
 *     언리얼은 경로 규칙(`FPaths`)만 정적 함수이고 마운트 · 검색 상태는 플랫폼 파일 사슬(`IPlatformFile`) · 마운트 지점과 `UAssetManager` 의 검색 경로가
 *     객체로 가진다 — 여기서도 상태 없는 규칙(`isAssetIDChar` · `isExcludedForTarget` · `collectContentFiles`)만 정적으로 남긴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/ObserverSlot.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class IContentFileSource;
    enum class BuildTarget : uint8; // Core/Base/BuildTarget.h — 생성 쿠킹 표 헤더를 이 헤더의 모든 사용처에 끌어오지 않는다

    /** @brief 붙인 디스크 도메인을 뗐다는 알림입니다(인자는 정규화한 도메인 이름). 에셋 매니저가 받아 그 도메인 id 를 쥔 캐시 칸을 뗀다(`AssetPaths::onDiskDomainUnmounted`). */
    using DiskDomainUnmountedEvent = MulticastDelegate<void( string_view domain )>;

    /**
     * @brief 도메인 폴더 아래 종류 폴더입니다. 종류 셋(폴더 · id 앞 마디)의 표는 `Config/Build/ContentFolders.json` 의 `_typeFolders` 하나다.
     * @details 임포트 산출물은 따로 두지 않고 원본과 같은 상대 경로의 `resource`(원본이 `raw/dev` 면 `dev`)에 둔다(언리얼 .uasset 처럼 커밋한다). 산출물인지는 원본 `.meta` 의 산출물 표가 말한다(`AssetIdentityRules`).
     */
    ENUM()
    enum class ContentRootType : uint8
    {
        Authored,    ///< 배포 콘텐츠 — 사람이 적는 에셋과 임포트 산출물(`<도메인>/resource/`, 앞 마디 없는 맨 id)
        Source,      ///< 임포트 원본(`<도메인>/raw/`, id 는 `raw/<도메인>/…` — `AssetDomainRole::ImportSource`)
        Development, ///< 배포에 담지 않는 개발 전용 콘텐츠(`<도메인>/dev/`, id 는 `dev/<도메인>/…` — 자동화 시나리오 · 시험 자료). 도메인마다 팩 하나로 굽는다(언리얼 `Developers` 폴더 자리)
        Count,
    };

    /**
     * @brief 코드가 이름 대신 역할로 묻는 id 도메인입니다. 이름은 `ContentFolders.json` 의 `_domainRoles`(ImportSource 는 `_typeFolders` 의 source 줄) 하나가 정하고 `AssetPaths::getDomainName` 으로 얻는다.
     * @details 콘텐츠 레이어(`engine` · `common` · `game` · `editor`)는 팩으로 굽는 콘텐츠 자리이고, 이 도메인들은 실행 · 도구가 붙이는 자리다(언리얼 `FPackageName::RegisterMountPoint` 의
     *          마운트 이름, 유니티 · Godot 의 설정에 적는 경로 이름). 표는 생성 헤더로 모든 구성에 구워 실행 때 빠질 수 없고, 줄이 빠지면 configure 가 멈춘다.
     *          배포 엔진도 푸는 역할은 Scratch · ImportSource 이고(작업 도메인 해석, 원본 id 를 로컬 전용으로 거르기), 나머지는 개발 · 에디터 코드만 묻는다.
     */
    ENUM()
    enum class AssetDomainRole : uint8
    {
        Scratch,         ///< 실행이 쓰고 버리는 작업 도메인. 디스크 자리는 실행 뿌리 아래(`AssetPaths::getScratchFolderPath`)
        ImportSource,    ///< 임포트 원본(`ContentRootType::Source`) id 의 앞 마디
        ImportScratch,   ///< 에디터 가져오기 사본의 그릇(작업 도메인 아래). `asset.import` 가 받는 폴더는 이 아래뿐이다
        Automation,      ///< 시나리오 기록이 자동화 산출물 폴더를 붙이는 디스크 도메인
        Autosave,        ///< 에디터 자동 저장 사본 폴더를 붙이는 디스크 도메인
        ScenarioFixture, ///< 시나리오 골든 · 테스트 입력(소스 트리 `Test/Integration/Scenario/Fixtures`)을 붙이는 디스크 도메인. 팩에 굽지 않는다
        Count,
    };

    /** @brief `AssetPaths::parseDomain` 이 가른 에셋 id 입니다. 글은 모두 받은 id 의 조각이다. */
    struct AssetDomainParts
    {
        string_view _domain{};   ///< 도메인 전체(`game` · `dev/engine` · `raw/dev/engine` · `dlc/<이름>`). 콘텐츠 도메인이 아니면 첫 마디. 도메인 이름뿐이거나 `/` 가 없는 id 면 빈 글
        string_view _relative{}; ///< 도메인 아래(`maps/hub/a.scene.xml`). `_domain` 이 비면 id 전체
    };

    /**
     * @class AssetPaths
     * @brief 콘텐츠 도메인 루트와 검색 루트를 해석하고, 논리 경로와 절대 경로를 서로 바꾸며, 저장 경로를 정합니다.
     * @note 읽기는 AssetIO 가 맡습니다. 에셋 소유권은 AssetManager 에 있습니다. 상태는 객체마다 따로다(파일 머리말) — 읽는 함수는 const 이고 여러 스레드가 같이 부른다.
     */
    class SW_API AssetPaths
    {
    public:
        /**
         * @brief 역할 @p role 의 도메인 이름(소문자, 마디는 `/` 로 잇는다)입니다. 도메인 이름을 코드에 적지 않고 이것으로만 얻는다(`AssetDomainRole`).
         * @details 작업 도메인(Scratch)은 시나리오 사본 · 편집기 테스트 · 머티리얼 미리보기가 쓰고 버리는 자리이고, 디스크 자리는 콘텐츠 트리 밖 실행 뿌리 아래다
         *          (`getScratchFolderPath`). 같은 체크아웃에서 나란히 도는 실행의 사본이 이 프로세스의 콘텐츠 트리에 없어 pid 꼬리를 달 일이 없다. 원본 도메인(ImportSource)은
         *          원본 id 의 앞 마디다(`<원본 도메인>/<산출물 id>`, 원본 ↔ 산출물 계산은 `AssetIdentityRules`). 배포 패키지에는 원본 폴더가 없어 풀리지 않는다.
         */
        [[nodiscard]] static string_view getDomainName( AssetDomainRole role );
        /** @brief 에셋 id @p assetID 가 작업 도메인 자신이거나 그 아래(대소문자 무시)면 true 입니다. */
        [[nodiscard]] static bool isScratchAssetID( string_view assetID );
        /**
         * @brief 작업 도메인(`AssetDomainRole::Scratch`)의 디스크 폴더(`<실행 뿌리>/<작업 도메인>` — `ProcessRoots::_run`)입니다. 프로세스 동안 바뀌지 않는다.
         * @details 폴더는 처음 쓸 때 생긴다(없어도 도메인이다 — 배포 실행이 기동마다 폴더를 만들지 않게).
         */
        [[nodiscard]] static const AbsolutePath& getScratchFolderPath();
        /**
         * @brief 에셋 id @p assetID 의 종류입니다. 첫 마디가 종류 표의 앞 마디(원본 · 개발 전용)면 그 종류, 아니면 `Authored` 입니다(대소문자 무시).
         * @details 작업 도메인 사본은 그 안에 같은 앞 마디를 둔다(`<작업 도메인>/<원본 도메인>/…`). 표 조회이고 폴더 이름은 보지 않는다.
         */
        [[nodiscard]] static ContentRootType findRootType( string_view assetID );

        /** @brief 배포 · 개발 전용 에셋 id 의 첫 마디 전부입니다(표의 도메인 · `dlc` · `dev`). 글이 에셋 경로 모양인지 첫 마디로 가른다 — 도메인이 빠진 `dev/x` 도 끊긴 참조로 걸리게 둘째 마디는 보지 않는다. */
        [[nodiscard]] static vector<string> collectReferenceDomains();
        /** @brief @p domain 이 검색 목록(`EngineConfig._assetSearch._listAssetSearchPriority`)에 적는 도메인이면 true 입니다 — 표의 도메인이나 `dlc`(고른 게임의 DLC 전부), 앞에 `dev/` 가 붙을 수 있다. */
        [[nodiscard]] static bool isSearchDomain( string_view domain );
        /**
         * @brief 에셋 id(또는 도메인) @p assetID 가 든 DLC 의 도메인 `dlc/<이름>`(소문자)입니다. 그 DLC 의 개발 전용 · 원본(`dev/dlc/<이름>` · `raw/dlc/<이름>`)도 같은 답이고, DLC 가 아니면 빈 글입니다.
         */
        [[nodiscard]] static string findDLCDomain( string_view assetID );
        /**
         * @brief 팩 루트(마운트 도메인) @p packRoot 가 파는 DLC 팩 `dlc/<이름>` 자신이면 true 입니다(대소문자 · 끝 `/` 무시). 그 DLC 의 개발 전용 팩(`dev/dlc/<이름>`)은 파는 팩이 아니라 false 다.
         * @details 이 팩만 스토어 AppID 를 갖는다. 매니페스트(`ContentPackManifest::validateForPack`)와 팩 헤더(`PackReader::open`)가 이 판정 하나로 본다.
         */
        [[nodiscard]] static bool isDLCPack( string_view packRoot );
        /**
         * @brief 콘텐츠 뿌리 @p contentRoot 에 폴더가 있는 @p listType 종류의 도메인(`engine` · `raw/engine` · `dev/game` · `dlc/<이름>` …)입니다. 도메인 차례이고 도메인 안은 @p listType 차례다.
         * @details 콘텐츠를 종류로 훑는 곳(에셋 DB · 임포트 · 에디터 색인)이 쓴다. 폴더는 `joinContentPath( contentRoot, 도메인 )` 이다.
         */
        [[nodiscard]] static vector<string> collectContentDomains( const AbsolutePath& contentRoot, const vector<ContentRootType>& listType );
        /**
         * @brief 콘텐츠 뿌리 @p contentRoot 의 배포 · 개발 전용 폴더 아래 확장자 @p extension(비면 모두)의 파일을 하위까지 모읍니다. 임포트 원본(`raw`)은 뺀다.
         * @details 콘텐츠 전체를 훑는 쿠커 · 임포터는 `FileUtil::collectFiles` 대신 이것을 쓴다. 뿌리가 폴더가 아니거나 목록을 끝까지 못 읽으면 false 입니다.
         */
        [[nodiscard]] static bool collectContentFiles( const AbsolutePath& contentRoot, string_view extension, vector<AbsolutePath>& outListFile );
        /**
         * @brief `collectContentFiles` 가 모은 파일의 에셋 id(`toContentAssetID`)를 @p outListAssetID 에 더합니다. 루트가 폴더가 아니면 더할 것이 없고 true 입니다.
         * @details 목록을 못 읽었거나 뿌리 밖 파일이 있으면 오류를 남기고 false 입니다. 루트 밖 파일만 빼고 나머지 id 는 더한다(부르는 쪽이 나머지를 계속 본다).
         */
        [[nodiscard]] static bool collectContentAssetIDs( const AbsolutePath& contentRoot, string_view extension, vector<string>& outListAssetID );
        /**
         * @brief 콘텐츠 뿌리 @p contentRoot 에 있는 공용 팩(`constant::path::kArrSharedPack`) 밖 도메인(DLC · 게임 · 개발 전용)입니다. 폴더가 없는 몫은 들지 않는다.
         * @details id 의 디스크 자리는 `joinContentPath` 다. 쿠커 · 셰이더 스탬프 · 에디터가 함께 쓰는 나열 하나다.
         */
        [[nodiscard]] static vector<string> collectProjectDomains( const AbsolutePath& contentRoot );

        /**
         * @brief @p ch 가 에셋 id 에 오는 글자(`[a-z0-9_.-/]`, 대소문자 무시)면 true 입니다. 에셋 id 의 문자 집합은 여기 하나다.
         * @details 글 안에서 참조의 앞뒤 경계를 찾는 훑기(에디터 에셋 색인, 옮기기의 참조 고쳐 쓰기)가 같은 집합을 써야 한쪽이 찾은 참조를 다른 쪽이 고친다.
         *          글에 적힌 참조는 대문자가 섞일 수 있어 대소문자를 접는다(id 는 `normalizeAssetID` 가 소문자로 맞춘다).
         */
        static bool isAssetIDChar( utf8 ch );
        /** @brief @p path 가 @p listDomain(소문자 도메인 이름) 가운데 하나의 아래(`isUnderDomain`)면 true 입니다. */
        static bool startsWithDomain( string_view path, const vector<string>& listDomain );
        /**
         * @brief 에셋 id @p assetID 가 도메인 @p domain 아래(`<도메인>/…`, 도메인 이름은 대소문자 무시)면 그 아래 부분(원래 표기)이고, 아니면 빈 글입니다.
         * @details 도메인 아래 판정은 이것 하나다(캐시 내리기 · 참조 검사 · 뿌리 종류 · 원본과 산출물 id). 도메인 이름뿐인 글은 아래가 아니다.
         */
        [[nodiscard]] static string_view findUnderDomain( string_view assetID, string_view domain );
        /** @brief 에셋 id @p assetID 가 도메인 @p domain 아래면 true 입니다(`findUnderDomain` 이 빈 글이 아님). */
        [[nodiscard]] static bool isUnderDomain( string_view assetID, string_view domain ) { return findUnderDomain( assetID, domain ).empty() == false; }
        /**
         * @brief 에셋 id @p assetID 를 도메인(`game` · `dev/engine` · `dlc/<이름>`)과 그 아래로 가릅니다.
         * @details 도메인을 가르는 곳(리다이렉트 표 자리 · 참조 패턴 · 옮기기 미리보기)은 이것 하나를 쓴다. 파이썬 `make_redirect_table_id` 와 같은 규칙이다.
         */
        [[nodiscard]] static AssetDomainParts parseDomain( string_view assetID );
        /**
         * @brief 디스크 경로 @p diskPath 의 에셋 id 입니다(`joinContentPath` 의 짝). 디스크 경로를 에셋 id 로 되돌리는 길은 이것과 `toAssetID` 둘이다.
         *        작업 도메인 폴더 아래는 `scratch/…`, 콘텐츠 루트 @p contentRoot 의 종류 폴더 아래는 그 도메인의 id 입니다(파일 머리말의 표).
         *        콘텐츠 루트 밖이거나 종류 폴더 밖(`Content/<도메인>/x` · 다른 게임의 폴더)이면 빈 글입니다.
         * @details 서비스를 찾지 않고 루트만 받은 쪽(임포터 · 핫 리로드 · 색인 워커)이 쓴다. 아래 부분은 원래 표기를 둔다(구분자만 `/`). Linux 에서 다시 디스크로 이을 때 같은 파일이어야 한다.
         *          붙인 디스크 도메인은 이 모양이 아니라 `toAssetID` 로 푼다.
         */
        [[nodiscard]] static string toContentAssetID( const AbsolutePath& contentRoot, string_view diskPath );
        /**
         * @brief 디스크 경로 @p diskPath 가 든 체크아웃의 콘텐츠 루트입니다 — 가장 가까운 조상 `Content`(`constant::path::kContentFolder`).
         *        작업 도메인 폴더 아래는 그 부모(실행 뿌리)입니다. 콘텐츠 루트 아래가 아니면 없음입니다.
         * @details 콘텐츠 루트를 받지 않는 임포터 내부(결과의 형식 폴더 · 중첩 원본 자취)가 쓴다.
         *          루트를 아는 쪽은 그 루트로 `toContentAssetID` 를 부른다. 돌려주는 루트는 쓰기 경로(`AbsolutePath`)라 받는 경로도 그 형식이다.
         *          읽기 전용 `DiskPath` 를 글로 되돌려 쓰기 경로를 다시 짓지 않는다.
         */
        [[nodiscard]] static optional<AbsolutePath> findContentRootOf( const AbsolutePath& diskPath );
        /**
         * @brief 콘텐츠 루트 @p contentRoot 기준 에셋 id @p assetID 의 디스크 자리를 글로만 잇습니다(디스크를 보지 않는다). 작업 도메인(`AssetDomainRole::Scratch`)은 `getScratchFolderPath` 아래,
         *        콘텐츠 도메인은 그 도메인 폴더의 종류 폴더 아래입니다(도메인 이름만이면 그 종류 폴더 자신).
         * @return 콘텐츠 도메인이 아닌 id(도메인 없는 키 · 붙인 디스크 도메인 · `dev` · `raw` 뿐인 글)는 자리가 없어 빈 경로입니다.
         * @details 도메인 아래 부분은 원래 표기대로 잇는다. 접은 키로 자르면 Linux 에서 다른 파일이 된다. 붙인 디스크 도메인과 검색 순서는 보지 않으니 그런 id 는 `toDiskPath` 로 푼다.
         *          서비스를 찾지 않고 루트만 받은 쪽(에디터 에셋 색인의 작업 스레드)이 쓴다.
         */
        [[nodiscard]] static AbsolutePath joinContentPath( const AbsolutePath& contentRoot, string_view assetID );
        /**
         * @brief `joinContentPath` 의 짝입니다. 에셋 id @p assetID 의 디스크 자리 @p diskPath 에서 콘텐츠 루트를 되찾는다(글로만 — 디스크를 보지 않는다).
         * @details 자리의 끝은 `<도메인 폴더>/<종류 폴더>/<도메인 아래 부분>` 이라 그만큼 뗀다. 작업 도메인 id 는 콘텐츠 루트와 상관없이 풀리므로(`getScratchFolderPath`) 자리에서 id 를 뗀 앞부분이다.
         *          콘텐츠 도메인이 아닌 id 이거나 자리가 그 꼴로 끝나지 않을 만큼 짧으면 없음입니다.
         */
        [[nodiscard]] static optional<AbsolutePath> findContentRoot( const DiskPath& diskPath, string_view assetID );

        /**
         * @brief @p assetPath 가 빌드 타깃 @p target 이 패키지에서 빼는 에셋 종류면 true 입니다. Game 은 아무것도 빼지 않는다.
         * @details 팩 쿠커(`PackCooker`)가 그 타깃의 팩을 구울 때 쓴다. 호스트 상태(`setHostTarget`)를 바꾸지 않고 같은 표 · 같은 맞춤 규칙을 쓴다.
         */
        static bool isExcludedForTarget( BuildTarget target, string_view assetPath );

        /** @brief 빈 객체입니다. `initialize` 전에는 루트가 없어 어떤 id 도 풀지 않습니다. */
        AssetPaths();
        ~AssetPaths();

        AssetPaths( const AssetPaths& )            = delete;
        AssetPaths& operator=( const AssetPaths& ) = delete;

        /**
         * @brief 실행 파일 위치로 정한 루트(`ProcessRoots`)에서 도메인 루트와 검색 루트를 채웁니다. `Content/` 가 없으면(패키지) 느슨한 콘텐츠 루트는 빈다.
         * @param listBasePriority 설정을 읽기 전의 검색 우선순위(구성 때 베이크한 `EngineConfig.json` 사본의 값). 소유자가 읽어 넘긴다. 이미 우선순위가 있으면 쓰지 않는다.
         * @return 실패는 우선순위가 빈 경우 하나이고 그 까닭(`AssetPaths.SearchPriorityMissing`)을 남긴 뒤 false 입니다. 이미 성공했으면 다시 채우지 않고 true 입니다.
         * @warning 소유자가 직렬 구간(기동)에서 한 번 부른다. 읽는 쪽과 겹치지 않는다.
         */
        [[nodiscard]] bool initialize( const vector<string>& listBasePriority );
        /** @brief `initialize` 가 성공했으면 true 입니다. */
        bool isInitialized() const;

        /**
         * @brief 에셋 id 를 디스크에 있는 낱개 파일 · 폴더로 풉니다(있을 때만). 팩은 보지 않습니다.
         * @param assetID 팩 상대 키(검색 순서로 이긴 것) 또는 도메인으로 시작하는 전역 ID(`engine/…` · `dev/game/…`). 디스크 경로는 받지 않는다(빈 값).
         * @return 있으면 디스크 경로, 없으면 빈 값입니다. 런타임 에셋 읽기 · 나열은 이 결과가 아니라 팩까지 보는 `AssetIO` 를 씁니다.
         *         없는 파일의 자리(만들 곳)는 `toDiskPath` 다.
         * @note 소문자 키로 먼저 찾고, 못 찾으면 원래 표기로 한 번 더 찾습니다(대소문자를 가리는 파일시스템). 쿠킹 세션이 열려 있으면 쿠킹 폴더를 먼저 봅니다(`openCookSession`).
         */
        [[nodiscard]] optional<DiskPath> findLooseFile( string_view assetID ) const;

        /**
         * @brief 에셋 폴더 id 에 맞는 디스크 폴더 전부를 검색 순서로 모읍니다(폴더 나열 `AssetIO::collectAssets` 용).
         * @details 도메인이 붙은 id 는 그 도메인 폴더 하나, 도메인 없는 키는 검색 순서의 모든 에셋 폴더 아래 같은 하위 폴더다 — 팩 나열(우선순위 순 합집합)과 같은 규칙.
         *          `findLooseFile` 은 이긴 하나만 돌려줘, 나열에 쓰면 소스 구성에서만 다른 도메인의 파일이 빠졌다.
         */
        void collectLooseFolders( string_view folderID, vector<DiskPath>& outListFolder ) const;

        /**
         * @brief 에셋 id 를 디스크 경로로 풉니다(`toAssetID` 의 짝). 낱개 파일 · 폴더의 자리를 정하는 입구 하나다. 결과는 읽기 경로이고 쓰는 자리는 문을 지난다(에디터 `AssetWriter`, 나머지는 `AssetWriteKey` 의 친구).
         *        에디터 · 쿠커 · 도구가 디스크 자리를 알 때 쓴다. 런타임 내용 읽기는 팩까지 보는 `AssetIO` 다.
         * @param assetID 전역 id(`engine/…` · `dev/game/…` · 붙인 디스크 도메인)는 그 도메인 루트 아래(파일이 아직 없어도),
         *        상대 키는 검색 순서로 이긴 있는 파일이다(읽은 그 파일에 쓴다).
         * @return 디스크 경로입니다. 디스크 경로(절대) · `..` · 아직 없는 상대 키(어느 도메인에 만들지 모른다)는 이유를 오류로 남기고 빈 값입니다 — 작업 폴더로 물러나지 않는다.
         * @details 예전에는 문자열 하나가 에셋 id 이거나 디스크 경로였고(`getWritePath`), 저장 함수마다 어느 쪽을 받는지가 달랐다(같은 이름 `saveToFile`).
         *          대소문자. 에셋 id 는 소문자인데 붙인 디스크 도메인의 폴더는 대소문자가 섞일 수 있다. 대소문자를 구분하는 파일 시스템(Linux)에서는 이미 있는 폴더
         *          성분은 디스크 표기를 쓰고, 없는 성분부터는 id 의 표기를 씁니다. 콘텐츠 트리의 도메인은 소문자 규칙이라 모든 플랫폼에서 소문자로 잇습니다.
         */
        [[nodiscard]] optional<DiskPath> toDiskPath( string_view assetID ) const;
        /**
         * @brief 새로 만드는 디스크 자리 @p diskPath 가 콘텐츠 뿌리(`Content/`) 아래면 그 아래 부분이 소문자인지 봅니다(`FileWritePolicy::registerCreateRule` — `initialize` 가 건다).
         * @return 대문자가 있으면 그 상대 경로가 대상인 오류입니다. 콘텐츠 트리 밖은 늘 통과합니다.
         * @details 엔진 밖에서 넣은 파일은 만들기 규칙을 지나지 않는다 — 대소문자를 가리는 파일 시스템에서 원래 표기로만 찾은 파일(`findLooseFile`)도 이 규칙으로 거절한다.
         */
        [[nodiscard]] static expected<void> validateLowercaseAssetName( string_view diskPath );
        /**
         * @brief @p diskPath 가 버전 관리 트리(콘텐츠 뿌리 `Content/`)이면 true 입니다 — 그 자리의 읽기 전용은 체크아웃하지 않은 파일이다(`FileWritePolicy::registerCheckoutRule` — `initialize` 가 건다).
         * @details 작업 도메인(`scratch`)은 콘텐츠 뿌리 밖의 작업 사본이라 들지 않는다. 시나리오가 잠긴(읽기 전용) 원본을 복사하면 속성이 따라오는데, 그 사본의 정리를 막으면 안 된다.
         */
        [[nodiscard]] static bool isUnderSourceControl( string_view diskPath );

        /**
         * @brief 디스크 경로를 에셋 id(전역 id. 예: `game/maps/hub/x.scene.xml`, 소문자와 `/`)로 바꿉니다.
         * @param diskPath 디스크 경로입니다.
         * @return 에셋 id 입니다. 붙인 디스크 도메인(`mountDiskDomain`) 폴더 아래면 `<도메인>/…`, 콘텐츠 루트 아래면 `toContentAssetID` 의 답입니다. 그 밖이면 빈 문자열입니다.
         * @details 예전에는 한 함수가 디스크 경로 · 프로젝트 기준 경로(`Content/…`) · 에셋 id 를 모두 받고 상대 글이 무엇인지 추측했다 — 작업 폴더 기준 디스크
         *          디스크 상대 경로가 id 로 읽혀 쿠킹 기록 · 버그 리포트 저장이 다른 파일을 가리켰다. 이제 글 정규화는 `normalizeAssetID` 이고, 둘 다 받는 입구는 없다
         *          (언리얼 `FPackageName::TryConvertFilenameToLongPackageName` 과 이름 검사가 따로인 것과 같다).
         */
        string toAssetID( const DiskPath& diskPath ) const;
        /**
         * @brief 에셋 id 글을 맞춥니다(소문자 · `/` · 앞의 `./` 를 뗀다). 디스크를 보지 않는 순수 글 변환입니다.
         * @return 맞춘 id 입니다. 비었거나 `..` 로 올라가거나 디스크 경로(절대)이거나 `:` · NUL 이 들었으면 빈 문자열입니다.
         */
        static string normalizeAssetID( string_view text );
        /**
         * @brief 도메인(`game`)과 도메인 기준 경로(`maps/a.scene.xml`)를 이어 맞춘 에셋 id 입니다(`normalizeAssetID`).
         * @details 팩 쿠커 · 팩 고르기가 이것으로 id 를 짓고, 콘텐츠 훑기(`AssetCookPath::collectFilesToCook`)도 같은 `normalizeAssetID` 를 지나 두 길의 id 가 같다.
         */
        static string makeAssetID( string_view domain, string_view domainRelativePath );

        /**
         * @brief 이 객체를 쓰는 호스트의 빌드 타깃(Client · Server)을 정합니다. 그 타깃이 패키지에서 빼는 에셋 묶음
         *        (`Config/Build/CookContract.json` 의 `target_excluded_asset_types` — 묶음은 종류 표 `AssetTypeDesc::_excludeGroup`. 서버는 텍스처, 셰이더 바이너리, 오디오)는 이 호출 뒤부터
         *        없는 것으로 취급합니다. 읽기는 조용히 false 를 반환하고 `hasAsset` 도 false 입니다("파일 없음" 경고와 오류를 남기지 않습니다).
         * @details 팩 쿠커(`PackCooker`, `isExcludedForTarget`)가 같은 테이블로 그 파일을 팩에서 뺀다. 엔진 기동 첫머리(`Engine::initialize`)에서
         *          한 번 부르고, 그 뒤로는 읽기만 한다. 부르지 않은 객체(테스트 하네스)와 Game 은 아무것도 빼지 않는다.
         */
        void setHostTarget( BuildTarget target );
        /** @brief @p assetPath(에셋 id, 팩 상대 키, 절대 경로)가 이 호스트가 읽지 않는 에셋 종류면 true 입니다(`setHostTarget`). */
        bool isExcludedForHost( string_view assetPath ) const;

        /**
         * @brief 콘텐츠 파일을 읽는 소스입니다. 걸린 것이 없으면 데스크톱 · 웹은 디스크(웹은 가상 파일 시스템)이고, 파일 경로로 열리지 않는 Android 는 치명 오류로 멈춘다(디스크로 조용히 가지 않는다).
         * @details 경로를 푸는 객체가 그 경로를 읽는 소스도 든다(언리얼 `IPlatformFile` 사슬이 마운트와 읽기를 함께 갖는 자리).
         */
        const IContentFileSource& getFileSource() const;
        /** @brief 콘텐츠 소스를 거는 구독입니다. 구독이 사라지면 플랫폼 기본으로 돌아갑니다. 이 객체보다 먼저 놓아야 한다. */
        using FileSourceSubscription = ObserverSlot<const IContentFileSource>::Subscription;
        /**
         * @brief @p pSource 를 콘텐츠 소스로 겁니다. 이미 걸려 있으면 이중 등록 단언이고 빈 구독입니다(덮어쓰지 않는다). 읽기 스레드가 돌기 전(기동)이나 테스트에서만 부릅니다.
         * @details `AssetManager` 의 팩은 만들 때의 소스를 계속 쓴다 — 뒤에 건 소스는 낱개 파일 읽기(`AssetIO`)만 바꾼다.
         * @param pSource 호출자가 소유한다. 구독보다 오래 살아야 한다.
         */
        [[nodiscard]] FileSourceSubscription setFileSource( const IContentFileSource* pSource );

        /**
         * @brief 콘텐츠 루트 밖의 디스크 폴더 하나를 도메인 이름으로 붙입니다. 그 도메인의 id(`<domainName>/<key>`)는 그 폴더의 파일로 풀립니다.
         * @details 에셋 입구(`AssetIO::read*Resource` · `hasAsset`)는 에셋 id 만 받고 OS 경로는 오류로 거절합니다.
         *          루트 밖 디스크 파일(테스트 케이스 임시 폴더, 도구 작업 폴더)을 캐시 · 로더가 에셋으로 읽어야 할 때 이 함수로 붙이고 id 로 부릅니다.
         *          붙인 도메인은 낱개 파일 금지 구성(배포본)에서도 디스크에서 읽습니다 — 붙인 쪽이 고른 것이고, 팩에는 없습니다.
         *          콘텐츠 루트 안의 폴더는 붙일 수 없습니다(배포본의 팩 전용 규칙을 지나 낱개 에셋을 읽는 길이 된다).
         * @return 이름이 비었거나 `/` · `:` · `..` 가 들었거나, 폴더가 없거나, 콘텐츠 루트 안이거나, 같은 이름이 다른 폴더에 붙어 있으면 false 입니다(오류 로그).
         *         같은 이름을 같은 폴더에 다시 붙이면 true 입니다.
         */
        [[nodiscard]] bool mountDiskDomain( string_view domainName, const AbsolutePath& diskFolder );
        /**
         * @brief `mountDiskDomain` 으로 붙인 도메인을 뗍니다(푼 경로 캐시를 비우고, 합성 기록은 떼기 알림을 받는 쪽이 지운다). 붙인 쪽이 범위를 끝낼 때 부릅니다(테스트 픽스처 · 도구 작업).
         * @details 뗀 뒤 `onDiskDomainUnmounted` 를 알린다. 같은 이름을 다른 폴더에 다시 붙이면 같은 id 가 다른 파일을 가리키므로 앞 폴더에서 읽은 캐시 칸이 남으면 안 된다.
         * @return 그 이름이 붙어 있지 않았으면 false 입니다 — 짝이 맞지 않는 떼기는 부른 쪽의 결함이다.
         */
        [[nodiscard]] bool unmountDiskDomain( string_view domainName );
        /**
         * @brief 디스크 도메인을 뗄 때마다 부르는 칸입니다. 이 층(Content)은 캐시를 모르므로 위 층(`AssetManager`)이 구독해 그 도메인의 캐시 칸을 뗀다.
         * @details 언리얼도 `FPackageName::UnRegisterMountPoint` 가 `OnContentPathDismounted` 를 알리고, 에셋 레지스트리가 받아 그 경로 아래 것을 버린다.
         */
        [[nodiscard]] DiskDomainUnmountedEvent& onDiskDomainUnmounted();
        /** @brief @p assetID 가 `mountDiskDomain` 으로 붙인 도메인 아래면 true 입니다. 그 id 는 팩을 보지 않고 디스크에서만 읽습니다. */
        bool isMountedDiskDomainID( string_view assetID ) const;
        /**
         * @brief @p assetID 가 서버와 나누지 않는 id 면 true 입니다. 붙인 디스크 도메인이거나 원본(`raw/…`, `findRootType` 가 `Source`)입니다.
         * @details 원본은 개발 머신의 임포트 원본이라 서버가 갖지 않고, 그 id 를 바깥으로 내보내면 내부 폴더 구조가 드러난다.
         */
        [[nodiscard]] bool isLocalOnlyID( string_view assetID ) const { return isMountedDiskDomainID( assetID ) || findRootType( assetID ) == ContentRootType::Source; }
        /** @brief `mountDiskDomain` 으로 붙인 도메인 이름(소문자, `/` 없음)을 @p outListDomain 에 담습니다(먼저 비운다). 붙인 순서입니다. */
        void collectMountedDiskDomains( vector<string>& outListDomain ) const;
        /** @brief 붙인 디스크 도메인 목록의 세대입니다. 붙이고 뗄 때마다 오른다 — 목록으로 지은 표가 판정마다 목록을 복사해 견주지 않고 이 수만 견준다. */
        [[nodiscard]] uint64 getDiskDomainGeneration() const;

        /** @brief `Content/` 폴더의 절대 경로입니다. 표시와 감시용 최상위이며 검색 루트는 아닙니다. 참조는 이 객체가 사는 동안 유효합니다. */
        const AbsolutePath& getRootFolderPath() const;
        /**
         * @brief 에셋 id @p assetID 의 자리를 `joinContentPath` · `toContentAssetID` 로 잇고 되돌릴 때 넘기는 콘텐츠 루트입니다 — 작업 도메인(`scratch/…`)은 실행 뿌리(`getScratchFolderPath` 의 부모), 나머지는 `getRootFolderPath`.
         * @details 콘텐츠 루트를 받는 코드(임포트 스탬프 · 임포터)가 콘텐츠 트리가 없는 프로세스에서도 작업 도메인 id 를 다루게 한다.
         */
        [[nodiscard]] const AbsolutePath& getRootFolderPathFor( string_view assetID ) const;

        /**
         * @brief 에셋 검색 루트 우선순위를 설정합니다(예: EngineConfig._assetSearch._listAssetSearchPriority).
         * @param listPriority 우선순위 도메인 목록(예: "dlc", "game", "dev/game", "common"). `dlc` · `dev/dlc` 는 디스크에 있는 DLC 폴더 전부로 이름 차례대로 펼친다
         * @return 우선순위를 다시 설정했으면 true 입니다.
         * @note 기존 경로 해석 캐시는 저절로 비워집니다.
         * @warning 검색 목록 · 루트 · 호스트 제외 그룹은 불변 표로 들고 락 없이 읽는다(쓰기는 새 표로 갈아 끼운다). 쓰는 API(`setSearchPriority` · `setHostTarget`)는
         *          병렬 단계(워커 · 병렬 본문) 밖, 메인 스레드의 직렬 구간에서만 부른다 — 쓰기끼리 겹치면 나중 것이 앞 것을 지운다(로그 단언이 남는다).
         */
        bool setSearchPriority( const vector<string>& listPriority );

        /** @brief 지금 쓰는 검색 우선순위 토큰 목록을 반환합니다. */
        const vector<string>& getSearchPriority() const;

        /**
         * @brief 캐시해 둔 에셋 경로 해석 결과를 모두 비우고 그 저장소까지 해제합니다.
         * @details 부르는 때: 검색 목록이 바뀔 때, 에디터의 파일 감시가 콘텐츠 트리의 변경을 알릴 때(`FileChangeWatcher`). 이 프로세스의 `FileUtil` 이 만들거나 지운 파일은
         *          부르지 않아도 된다 — 캐시 칸이 `FileUtil::getCreationEpoch` · `getRemovalEpoch` 로 스스로 낡음을 안다. 바깥 프로세스가 바꾼 파일만 이 호출이 필요하다.
         */
        void clearPathCache();

        /** @brief 쿠킹 세션(`CookSession`)이 열려 있으면 true 입니다. 어느 스레드에서도 된다. */
        bool isCookSessionOpen() const;

        /**
         * @brief 파일이 그대로여도 같은 에셋 id 가 다른 결과로 읽힐 수 있게 바뀐 횟수입니다(합성 문맥 — 로드 축 태그 · 덮어쓰기 층). 어느 스레드에서도 된다.
         * @details 읽어 둔 결과를 다시 써도 되는지 보는 쪽(`AssetReadDigest`)이 견준다. 문맥의 주인은 직렬화 층(`AssetComposition`)인데 에셋 입구는 그 층을 include 하지 못해
         *          (층 안 순환) 주인이 바뀔 때마다 바뀐 키를 여기에 알린다(`markReadContextChanged`).
         */
        [[nodiscard]] uint64 getReadContextRevision() const;
        /** @brief 번호 @p sinceRevision 뒤에 문맥 키 @p key(`AssetReadTrace::recordContextRead`)가 바뀌었으면 true 입니다. 어느 스레드에서도 된다. */
        [[nodiscard]] bool isReadContextChanged( const string& key, uint64 sinceRevision ) const;
        /** @brief 문맥 키 @p keys 가 바뀌었습니다(`AssetComposition` 의 변경 알림이 부른다). 번호를 올리고 키마다 그 번호를 적습니다. */
        void markReadContextChanged( const vector<string>& listKey );

        /**
         * @brief 상태 전부(불변 경로 표 · 붙인 디스크 도메인 · 해석 캐시)입니다. 정의는 .cpp 에 둔다 — 잠금 · 해시 맵이 헤더로 새지 않게.
         * @details 이름만 공개다(.cpp 의 내부 도우미가 받는다). 밖에서는 불완전 형식이라 만들거나 읽을 수 없다.
         */
        struct State;

    private:
        friend class CookSession; // 열기 · 닫기는 RAII 토큰만 부른다. 짝 없는 닫기는 깊이를 -1 로 만들어 다음에 연 세션을 닫힌 것으로 보이게 한다

        /**
         * @brief 쿠킹 세션을 열고 닫습니다(겹쳐 열 수 있다). 열린 동안 작업 범위(`CookJob`) 밖의 에셋 읽기가 오류가 된다.
         * @details 에셋을 읽는 길의 상태라 경로 상태와 같은 주인이 든다(언리얼 쿠커의 `IsCookingInEditor` 상태가 쿠커 객체에 있는 자리).
         *          열린 동안 쿠킹 폴더 @p cookedFolder 를 콘텐츠 루트 위에 읽기 전용으로 덮는다. 콘텐츠 루트 아래 자리로 풀리는 id 는 쿠킹 폴더의 같은 상대 자리에 파일이 있으면
         *          그 파일로 풀린다(`findLooseFile`). 쿠킹본이 가리키는 산출물(`<씬>.cooked.heightfield` 따위)을 쿠킹의 검증 짓기가 배포와 같은 id 로 읽게 하려는 것이다.
         *          쓰는 자리(`toDiskPath`) · 폴더 나열(`collectLooseFolders`)은 덮지 않는다. 덮는 층을 여는 길은 이것 하나라 쿠킹 프로세스 밖에서는 생기지 않는다.
         * @return 쿠킹 폴더가 절대 경로가 아니거나 콘텐츠 루트 안이거나, 이미 열린 세션이 다른 쿠킹 폴더를 덮고 있으면 오류를 남기고 false 이며 세션을 열지 않는다.
         */
        [[nodiscard]] bool openCookSession( const AbsolutePath& cookedFolder );
        void               closeCookSession();

    private:
        unique_ptr<State> _pState;

        SW_SUBSYSTEM_SLOT( AssetPaths, Required, GameVisible );
    };
} // namespace sw
