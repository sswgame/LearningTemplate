/**
 * @file PackDependencySet.h
 * @brief 쓰는 것만 담는 쿠킹의 고르기입니다 — 뿌리에서 참조를 따라 닿는 파일을 모읍니다. 팩 쿠커(`PackCooker`)가 도메인 팩마다 이 집합의 파일만 담는다.
 * @details 언리얼 쿠커가 맵 · Primary Asset(규칙 `AlwaysCook`)에서 시작해 참조된 패키지만 쿠킹하는 것과 같다(기억에 의존한 비교 — Primary Asset Rules 의 `CookRule`).
 *          - 뿌리: 엔진 코드가 상수로 읽는 에셋(`SW_ASSET_COOK_ROOT`. 엔진 기본 에셋 표가 그 하나라 엔진 쪽은 그 칸들로 닿는다), 항상 담기 묶음(`PackCookRules::_listAlwaysCook`:
 *            게임 · 키트 코드가 이름으로 읽는 것, 맵), 게임 팩 매니페스트(`ContentPackManifest`)가 적은 줄(카탈로그 · 미니게임 · 게임 설정),
 *            게임 설정의 `<RequiredData type pack>` 이 가리키는 의존 팩의 매니페스트 줄,
 *            도메인 뿌리의 리다이렉트 표(`AssetRedirect` — 런타임이 이름으로 읽고, 옛 id 를 적는 글이라 훑지 않는다), 도메인마다의 태그 · 플래그 선언 표(`DeclarationCatalogSubsystem::kArrTableFile`),
 *            배포 엔진 설정 층의 렌더 파이프라인 계열(`PackDependencySet::Graph::Files::collectConfigRoots`).
 *          - 따라가기: 글 에셋의 참조 칸(`AssetReferenceFields` — 생성 표 + 손 표, `_base` 부모 포함)과 곁 파일(`AssetCompanionRule`). 임포트 산출물(머티리얼 · 셋)도 따라간다.
 *            폴더를 가리키는 참조는 그 아래 전부다(런타임이 폴더를 훑는다). 따라가지 않는 칸(`_listUnfollowedProperty`)은 런타임이 읽지 않는 도구 입력이다.
 *          - 빠진 참조: 담을 수 있는 파일도, 제외 규칙이 뺀 원본(셰이더 원본 — 쿠킹본은 스테이징에 있다)도 아니면 오류다. 조용히 빼지 않는다. 검사하지 않는 도메인(`scratch/`)은 보지 않는다.
 *          - 항목 단위: 큰 카탈로그(`_listEntryCatalog` — 외형 · 아이템)는 쓰는 항목만 따라간다. 쓰는 항목은 닿은 글의 id 칸이 부른 것과 그 항목이 다시 부른 것이다.
 *            id 칸은 `CatalogKey<Tag>` 칸(구운 칸 줄 `DataCatalogKeyField`, 주인 형식과 칸으로 맞춘다)과 손 형식 칸(`_listEntryIDProperty`, 칸 이름으로 맞춘다) 둘이다.
 *            폴더 참조 · 항상 담기 · `#` 없는 파일 참조로 닿으면 전부 쓰인다(캐릭터 편집 화면처럼 표 전체를 보여 주는 쪽). 언리얼은 애셋 단위라 이런 판정이 없다 — 데이터 테이블은 통째로 참조를 끈다(기억).
 *          - 스테이징 산출물: `PackStagedSelection` — 원본이 쓰일 때만 담는다.
 *          - 읽기는 `PackDependencySet::Graph::ISource` 로 받는다 — 쿠커는 디스크 입구(`AssetIO`)로, 테스트는 메모리로 읽는다.
 *          - 파일마다의 사실(참조 · 불리는 항목 · 곁 파일)은 쿠킹 하나에 그래프 하나(`PackDependencySet::Graph`)가 한 번만 뽑는다 — 고르기마다(기동 필수, 씬마다) 같은 글을 다시 읽고
 *            풀지 않는다. 언리얼 애셋 레지스트리의 의존 그래프 위를 청크마다 걷는 것과 같은 모양이다(기억).
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct PackContentEntry;
    struct PackCookRules;
    struct PackEntryCatalog;
    struct PackEntryIDField;

    class AssetGUID;
    class AssetReferenceFields;
    class DataCatalogReferenceRules;
    class XMLNode;
    struct DataCatalogKeyUse;

    /** @brief 카탈로그 파일에 닿은 길입니다. */
    ENUM()
    enum class PackCatalogDependency : uint8
    {
        Whole, ///< 폴더 · 항상 담기 · 필수 데이터 · `#` 없는 파일 참조 — 모든 항목이 쓰인다
        Named, ///< `파일#id` — 이름이 불린 항목만 쓰인다
    };

    /**
     * @struct PackShaderBinary
     * @brief 셰이더 쿠킹 요청이 만드는 바이너리 하나의 원본과 출처입니다(`PackCooker::CookParams::_mapRequestedShaderBinary` 의 값).
     * @details 원본은 요청이 적은 셰이더 경로다. 바이너리 파일 이름(`<줄기>_<진입점>[_<순열>]`)을 `_` 로 잘라 원본을 짐작하면 줄기와 진입점에 `_` 가 든 쌍을 가리지 못한다.
     */
    struct PackShaderBinary
    {
        string                                   _sourceID;   ///< 원본 셰이더 에셋 id(`engine/shaders/post.hlsl`, 정규화)
        vector<shared_ptr<const vector<string>>> _listOrigin; ///< 출처 묶음 — `ShaderCookRequest::OriginAssets` 그대로(요청과 같이 든다, 복사하지 않는다)
    };

    /** @brief 바이너리의 스테이징 기준 id(`engine/shaders/bin/dx12/<파일>`, 정규화) → 그 원본과 출처입니다. */
    using PackShaderBinaryMap = unordered_map<string, PackShaderBinary>;

    /** @struct PackDependencySet @brief 고르기 결과입니다. */
    struct PackDependencySet
    {
        /**
         * @class Graph
         * @brief 쿠킹 하나의 참조 그래프입니다 — 파일마다의 사실을 처음 닿을 때 한 번 뽑아 두고, 고르기들(`PackDependencySet`)이 함께 걷습니다.
         * @details 넘긴 표 · 목록 · 읽기 입구를 빌려 쓴다(그래프보다 오래 살아야 하고 그동안 바뀌지 않아야 한다). 한 스레드가 쓴다.
         */
        class Graph
        {
        public:
            /** @brief 고르기가 글 에셋을 읽는 입구입니다. */
            class ISource
            {
            public:
                virtual ~ISource() = default;
                /** @brief 에셋 id(정규화 — 소문자 · `/`) @p assetID 의 글을 읽습니다. 읽지 못하면 false 입니다. */
                [[nodiscard]] virtual bool readText( const string& assetID, string& outText ) const = 0;
                /** @brief GUID @p guid 의 에셋 id(정규화)를 @p outAssetID 에 넣습니다. 팩 매니페스트(`ContentPackManifest`)의 줄을 풀 때 쓴다. 모르는 GUID 면 false 입니다. */
                [[nodiscard]] virtual bool tryGetAssetID( const AssetGUID& guid, string& outAssetID ) const = 0;
            };

            /** @struct Files @brief 고르기의 파일 목록입니다. id 는 모두 정규화한 에셋 id(`PathUtil::normalizePath`)다. */
            struct Files
            {
                unordered_set<string> _uniquePackable;              ///< 담을 수 있는 파일(굽는 도메인의 파일 중 제외 규칙을 지난 것)
                unordered_set<string> _uniqueExisting;              ///< 있는 모든 파일(제외 규칙이 뺀 것 포함) — 빠진 참조와 뺀 원본을 가른다
                vector<string>        _listDomain;                  ///< 굽는 모든 도메인(정규화). 도메인마다 선언 표(`DeclarationCatalogSubsystem::kArrTableFile`)가 뿌리다
                vector<string>        _listGameDomain;              ///< 굽는 게임(게임 프리셋의 팩 루트 `game`) — 그 게임이 싣는 팩 목록(`ContentPackList`)의 매니페스트 줄과 게임 설정이 필수 데이터 뿌리를 더한다
                bool                  _bIncludeAutomation{ false }; ///< 자동화 전용 묶음(`PackAlwaysCookRule::_bAutomationOnly`)을 뿌리로 쓰는가. 실행기(`IAutomationRuntime`)가 있는 구성만 참이다(Shipping · 전용 서버는 거짓)
                vector<string>        _listCodeRoot;                ///< 코드가 상수로 읽는 에셋(`AssetCookRoot` — 쿠커가 채운다). 어디에도 없으면 빠진 참조와 같은 오류다
                vector<string>        _listConfigRoot;              ///< 배포 엔진 설정 층이 읽는 에셋(`collectConfigRoots`). 어디에도 없으면 빠진 참조와 같은 오류다
                /**
                 * @brief 굽는 게임마다의 덮어쓰기 층 뿌리 폴더(`PackEngineSettings::_listAssetLayer` — 정규화, 아래 층이 먼저. 쿠커가 채운다).
                 * @details 층 파일은 아무도 경로로 가리키지 않는다(런타임이 원본을 읽을 때 `<층 뿌리>/<원본 id>` 를 찾는다). 그래서 뿌리 아래 전부가 고르기의 뿌리다. 없는 폴더는 빠진 참조와 같은 오류다.
                 */
                vector<vector<string>> _listGameLayerRoot;

                /**
                 * @brief 배포 엔진 설정 층(바탕 · 플랫폼 × 품질 단계, `ShippedRenderLayer::collect`)이 읽는 렌더 파이프라인 계열(`RenderSettings::_listRenderPipeline`)을 `_listConfigRoot` 에 채웁니다.
                 * @details 설정 파일(`Config/`)은 팩 밖이라 참조 칸으로 닿지 않는다. 언리얼 쿠커가 ini 의 에셋 경로(GameDefaultMap 류)를 뿌리로 넣는 자리다. 설정을 읽지 못하면 false 입니다.
                 */
                [[nodiscard]] bool collectConfigRoots();
            };

            /** @brief 글(또는 항목) 하나에서 뽑은 것입니다 — 따라갈 참조와 부르는 항목의 열쇠(`<이름 공간>\t<id>`). */
            struct Text
            {
                /** @brief 글(또는 항목)이 가리키는 참조 하나입니다. */
                struct Reference
                {
                    string                _path;  ///< 정규화한 에셋 id(파일 또는 폴더)
                    string                _field; ///< 칸 이름(오류 문구용)
                    PackCatalogDependency _reach{ PackCatalogDependency::Whole };
                };

                vector<Reference> _listReference;
                vector<string>    _listNamedKey;
            };

            /** @brief 파일 하나의 사실입니다. 항목 단위 카탈로그면 `_listEntry` 가 항목들이고 `_text` 는 항목 밖의 글이다. */
            struct File
            {
                /** @brief 항목 단위 카탈로그의 항목 하나입니다. */
                struct Entry
                {
                    string _key; ///< `<이름 공간>\t<id>`
                    Text   _text;
                };

                string                 _assetID;
                Text                   _text;
                vector<Entry>          _listEntry;
                vector<string>         _listCompanion; ///< 담을 수 있는 곁 파일
                uint8                  _bEntryCatalog : 1;
                uint8                  _bFailed       : 1; ///< 읽지 못한 글 · 깨진 카탈로그(처음 볼 때 오류를 남겼다). 닿은 고르기는 모두 실패다
                [[maybe_unused]] uint8 _reserved      : 6;

                File()
                    : _assetID{}
                    , _text{}
                    , _listEntry{}
                    , _listCompanion{}
                    , _bEntryCatalog{ SW_FALSE }
                    , _bFailed{ SW_FALSE }
                    , _reserved{ 0 }
                {
                }
            };

            /** @param catalogKeys `CatalogKey<Tag>` 칸을 아는 참조 표입니다(`DataCatalogReferenceRules::load`). 그 칸 값은 `PackEntryCatalog::_catalogKeyTag` 가 같은 카탈로그의 항목을 부른다 */
            Graph( const AssetReferenceFields& params, const DataCatalogReferenceRules& catalogKeys, const PackCookRules& rules, const Files& files, const ISource& source );
            ~Graph();

            Graph( const Graph& )            = delete;
            Graph& operator=( const Graph& ) = delete;

            /** @brief 담을 수 있는 파일 @p assetID 의 사실입니다. 처음이면 읽어 뽑는다. 돌려준 참조는 그래프가 사는 동안 그대로다. */
            const File& loadFile( const string& assetID );
            /** @brief 폴더 @p path 아래 담을 수 있는 파일입니다. 없으면 nullptr 입니다. */
            const vector<string>* findPackableUnder( const string& path ) const;
            /** @brief 있는 파일이 아래에 있는 폴더면 true 입니다. */
            bool isExistingFolder( const string& path ) const { return ContainerUtil::contains( _uniqueExistingFolder, path ); }
            /** @brief @p assetID 가 항목 단위 카탈로그면 그 규칙, 아니면 nullptr 입니다. */
            const PackEntryCatalog* findCatalogRule( string_view assetID ) const;

            /** @brief 굽는 도메인에 DLC(그 개발 전용 팩 포함)가 있으면 true 입니다. */
            bool hasDLC() const;
            /**
             * @brief 규칙의 패턴(항상 담기 `PackAlwaysCookRule` · 씬 청크 `PackSplitSettings::_listScenePattern`)에 맞춰 볼 id 입니다. 파는 DLC 팩(`dlc/<이름>`)의 파일은 같은 상대 경로의 게임 id(`game/<아래>`)이고 나머지는 그대로다.
             * @details DLC 뿌리는 게임 뿌리와 같은 상대 경로를 쓴다(FolderLayout "게임 여러 개 구조"). 게임 규칙(`game/maps/` 아래 전부)을 DLC 마다 다시 적지 않고 DLC 의 맵 · 정의 · 입력이 같은 규칙을 따른다
             *          (언리얼 Asset Manager 의 스캔 규칙이 플러그인 콘텐츠에도 같은 폴더 규칙으로 닿는 자리, 기억에 의존). 규칙이 닿는 팩(`PackRuleScope`)은 원래 id 로 본다.
             */
            [[nodiscard]] static string makeRuleMatchID( string_view assetID );

            const PackCookRules& getRules() const { return _rules; }
            const Files&         getFiles() const { return _files; }
            const ISource&       getSource() const { return _source; }

        private:
            void loadFile( const string& assetID, File& outFile );
            void readCatalog( const PackEntryCatalog& rule, const string& assetID, const string& text, File& outFile );
            /** @brief 글 @p text 의 참조 칸을 모읍니다. `파일#id` 는 그 항목을 부르고, `#` 없는 파일 참조는 파일 전부를 쓴다. */
            void collectReferences( string_view text, const string& assetID, Text& inoutText ) const;
            /** @brief @p node 와 그 아래의 id 칸(속성 · 요소 글 · `<item>` 목록)이 부르는 항목을 모읍니다. */
            void collectNamedEntries( XMLNode node, const string& assetID, Text& inoutText ) const;
            /** @brief 키 칸 값 @p use 가 항목 단위 카탈로그를 가리키면 그 항목을 부릅니다. 다른 카탈로그(무기 표)의 키는 담을 항목이 아니라 넘어간다. */
            void appendKeyUse( const DataCatalogKeyUse& use, Text& inoutText ) const;
            /** @brief 파일 @p assetID 안의 칸 @p fieldName 이 id 칸이면 그 이름 공간, 아니면 nullptr 입니다 — 그 파일의 팩에 닿는 칸만 본다(`PackRuleScope`). */
            const string* findIDFieldType( string_view fieldName, string_view assetID ) const;

        private:
            const AssetReferenceFields&                            _params;
            const DataCatalogReferenceRules&                       _catalogKeys;
            const PackCookRules&                                   _rules;
            const Files&                                           _files;
            const ISource&                                         _source;
            unordered_set<string>                                  _uniqueUnfollowedField;
            unordered_map<string, vector<const PackEntryIDField*>> _mapIDFieldType;       ///< id 칸 이름 → 그 이름의 칸들(팩마다 닿는 범위가 다를 수 있다 — `PackRuleScope`)
            unordered_map<string, const string*>                   _mapTagType;           ///< `CatalogKey` 항목 종류(`ItemDef`) → 그 카탈로그의 이름 공간(`PackEntryCatalog::_type`)
            unordered_map<string, vector<string>>                  _mapPackableUnder;     ///< 폴더 → 그 아래 담을 수 있는 파일(`_files._uniquePackable` 순서)
            unordered_set<string>                                  _uniqueExistingFolder; ///< 있는 파일이 아래에 있는 폴더
            unordered_map<string, unique_ptr<File>>                _mapFile;              ///< 뽑은 파일의 사실(주소가 고정된다)
        };

        unordered_set<string> _uniqueIncluded;           ///< 담을 파일(`_uniquePackable` 의 부분 집합)
        unordered_set<string> _uniqueReferencedExcluded; ///< 닿았지만 제외 규칙이 뺀 원본(셰이더 원본) — 그 쿠킹본(스테이징)만 담는다
        uint32                _rootCount{ 0 };           ///< 뿌리 수(항상 담기 + 필수 데이터)

        // 파일 머리말 참고.
        /**
         * @brief 뿌리에서 닿는 파일을 모읍니다.
         * @param uniqueDeferredRoot 항상 담기에 맞아도 뿌리로 쓰지 않는 파일(씬 청크로 미루는 씬 — 기동 필수 고르기). 다른 뿌리가 참조로 닿으면 담는다
         * @return 빠진 참조 · 읽지 못한 글 · 모르는 필수 데이터 종류가 하나라도 있으면(모두 오류로 남긴다) false 입니다. 그때도 끝까지 훑어 문제를 한 번에 알린다.
         */
        [[nodiscard]] static bool collect( Graph& graph, const unordered_set<string>& uniqueDeferredRoot, PackDependencySet& outResult );
        /**
         * @brief `collect` 와 같되 DLC 의 뿌리(DLC 팩의 매니페스트 줄 · 선언 표 · 항상 담기 …, 그 개발 전용 팩 포함)를 쓰지 않습니다 — 본편만 설치한 플레이어의 닿음이다.
         */
        [[nodiscard]] static bool collectBaseGame( Graph& graph, const unordered_set<string>& uniqueDeferredRoot, PackDependencySet& outResult );
        /**
         * @brief 본편 팩이 DLC 와 상관없이 같은지 봅니다. 본편만의 닿음은 @p outBaseReach 에 채운다.
         * @details 두 가지가 오류다(모두 알린다). 본편이 DLC 의 에셋을 가리킨다 — 사지 않은 플레이어에게는 그 에셋이 없다. DLC 만 닿는 본편 도메인의 에셋이 있다 — 이미 내보낸 본편 팩에 없어
         *          DLC 만 더 받은 플레이어가 찾지 못한다(언리얼 DLC 쿠킹이 본편 릴리스 버전에 없는 `/Game` 에셋을 거절하는 자리, 기억에 의존).
         * @param reach 뿌리 전부의 닿음(`collect`)
         */
        [[nodiscard]] static bool validateBaseGame( Graph& graph, const PackDependencySet& reach, PackDependencySet& outBaseReach );
        /**
         * @brief DLC @p dlcDomain(`dlc/<이름>`)이 쓰는 본편 에셋이 출시한 본편 빌드의 내용 목록 @p listReleasedEntry(`PackBuildRecord::_listEntry`)에 모두 있는지 봅니다. 없는 것은 모두 오류로 남긴다.
         * @details `validateBaseGame` 은 지금 소스로 구운 본편과 견준다. 출시 뒤에 본편에 더한 에셋을 DLC 가 쓰면 그 본편을 받지 않은 플레이어에게는 없다
         *          (언리얼 DLC 쿠킹의 `-BasedOnReleaseVersion` 자리, 기억에 의존). 있는지만 본다. 내용이 달라진 에셋은 본편 패치가 나른다.
         *          DLC 가 쓰는 것은 그 DLC 도메인의 담긴 파일에서 다시 걸은 닿음이다. 다시 걷기는 카탈로그를 통째로 따라가 넓으므로 실제로 담는 것(@p reach)만 견준다.
         * @param reach 뿌리 전부의 닿음(`collect`)
         * @return 다시 걷지 못했거나 목록에 없는 에셋이 있으면 false 입니다.
         */
        [[nodiscard]] static bool validateReleasedBaseGame( Graph& graph, const PackDependencySet& reach, string_view dlcDomain, const vector<PackContentEntry>& listReleasedEntry );
        /**
         * @brief 뿌리 @p listRoot(정규화한 id, 담을 수 있는 파일)에서만 닿는 파일을 모읍니다. 씬 하나의 닿음(씬 청크 나누기, `PackSceneChunkPlan`)에 쓴다.
         * @return `collect` 와 같은 실패 규칙입니다.
         */
        [[nodiscard]] static bool collectFromRoots( Graph& graph, const vector<string>& listRoot, PackDependencySet& outResult );
    };

    /**
     * @class PackStagedSelection
     * @brief 스테이징 산출물을 담을지 고릅니다. 산출물은 원본에서 나오므로 그 원본이 쓰일 때만 담는다.
     * @details 같은 폴더 · 같은 줄기(첫 `.` 앞)의 원본이 그 원본이다(`maps/a.scene.xml` → `maps/a.scene.bin` · `a.preload.json` · 내비, 프리팹 쿠킹본).
     *          셰이더 바이너리(`shaders/bin/<백엔드>/`)는 쿠킹 요청의 바이너리 표(`PackShaderBinaryMap`)가 적은 원본을 따른다.
     *          원본을 가릴 수 없는 산출물(스탬프 · 반사 목록 · 요청 밖 바이너리 · 같은 자리에 원본이 없는 산출물)은 담는다 — 모르는 것을 빼지 않는다.
     */
    class PackStagedSelection
    {
    public:
        /** @struct DomainSources @brief 도메인 하나의 있는 모든 원본 id 입니다(스테이징 산출물의 원본을 가린다). */
        struct DomainSources
        {
            string         _domain;
            vector<string> _listExistingID;
        };

        /** @brief 있는 원본 · 고르기 결과 · 셰이더 바이너리 표로 표를 만듭니다. */
        void rebuild( const vector<DomainSources>& listSource, const PackDependencySet& reach, const PackShaderBinaryMap& mapShaderBinary );
        /** @brief 도메인 기준 @p relativePath 의 산출물을 담으면 true 입니다. */
        [[nodiscard]] bool isSelected( string_view domain, string_view relativePath ) const;
        /** @brief 산출물과 그 원본을 잇는 열쇠 `<폴더 id>/<첫 . 앞 줄기>` 입니다. 팩 쿠커의 씬 청크 배정도 같은 열쇠를 쓴다. */
        [[nodiscard]] static string makeStemKey( string_view assetID );

    private:
        unordered_map<string, bool> _mapSourceStem;            ///< `<폴더 id>/<줄기>` → 그 줄기의 원본 가운데 쓰이는 것이 있는가
        unordered_set<string>       _uniqueUnusedShaderBinary; ///< 원본 셰이더가 쓰이지 않는 요청 바이너리 id
    };
} // namespace sw
