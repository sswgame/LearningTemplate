/**
 * @file PackCooker.h
 * @brief 도메인(`engine` · `common` · `game` · `dlc/<이름>` · `dev/<도메인>`)마다 팩 하나(`engine.pack` · `game.pack` · `dev_engine.pack`)를 베이크합니다. `App --cook-packs` · `--cook-all` 이 부릅니다.
 * @details 무엇을 담을지(이 파일)와 어떤 바이트가 되는지(`PackStreamWriter`)를 나눈다.
 *          - 담는 것(쓰는 것만): 도메인 폴더의 파일 중 `PackConfig` 의 제외(전역 · 규칙별 폴더 · 패턴), 셰이더 원본, 다른 백엔드의 셰이더 바이너리, 빌드 타깃이 빼는
 *            종류(`AssetPaths::isExcludedForTarget`, 런타임이 같은 표로 읽지 않는다)를 지나고, 뿌리에서 참조로 닿는 것(`PackDependencySet`, 뿌리 규칙은
 *            `PackConfig::_cookRules`)과, 스테이징 폴더(`<쿠킹 폴더>/<도메인>`)의 쿠킹 산출물. 씬 · 프리팹 쿠킹본은 그 원본이 담길 때만 담고, 셰이더 바이너리 같은 나머지 산출물은 다 담는다.
 *            고르기는 굽는 모든 도메인을 한 번에 본다 — `common` 은 게임이 쓰는 것만 담는다. 폴더째 담으면
 *            `common.pack` 이 게임이 쓰지 않는 캐릭터 · 소품까지 든다(359MB, 빈 게임 팩은 6MB).
 *            저작 원본 중 쿠킹본이 대신하는 것(번역 원문 · 번역 테이블 XML → `.locres`)은 `PackConfig` 의 제외 규칙(`Exclude_Localization_Authoring_Tables`)이 뺀다 — 언리얼도 `.locres` 만 출하한다.
 *            스테이징은 도메인 기준 같은 상대 경로로 들어간다. 소스 트리에 남은 쿠킹본(`AssetCookPath::isCookedOutput`)은 낡은 잔재라 넣지 않고 이름을 알린다.
 *          - 증분: 팩 하나가 쿠킹 작업 하나다(`CookCache::cookFile`). 입력은 읽은 파일마다의 내용 해시와 두 폴더의 목록이고, 설정(`PackConfig` 전체 · 셰이더 폴더 ·
 *            빌드 타깃)과 그 도메인에서 고른 파일 목록은 작업 키의 설정 해시다 — 다른 팩의 참조가 바뀌어 고른 것이 달라지면 다시 굽고, 같으면 다시 쓰지 않는다.
 *            고르기는 팩 작업들 앞의 범위 하나(`PackDependency`)에서 읽는다(쿠킹 세션은 작업 밖 읽기를 막는다). 무변경 재쿠킹은 팩을 다시 쓰지 않는다.
 *          - DLC: 매니페스트의 `dlcAppID` 를 그 도메인의 모든 팩 헤더에 적는다(마운트가 소유를 묻는다). 본편 팩은 DLC 가 있든 없든 같아야 하고 아니면 쿠킹 오류다(`PackDependencySet::validateBaseGame`).
 *            DLC 의 파일은 같은 상대 경로의 게임 규칙(항상 담기 · 씬 청크)을 따르고(`PackDependencySet::Graph::makeRuleMatchID`), DLC 의 씬 청크는 본편 계획 뒤에 더한다(`PackSceneChunkPlan::append`).
 *            본편 셰이더의 변형을 DLC 만 쓰면 그 DLC 팩이 싣는다(`findShaderVariantDLCs`). `-dlc-base` 는 출시한 본편의 내용 목록과 견준다(`PackCooker::CookParams::_releasedBaseRecordPath`).
 *          - 요약: 고르기가 도메인마다 담은 수 · 크기와 후보 수 · 크기를 한 줄씩 남긴다(`PackCooker.PackDependencyDomain`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"

#include "Dev/Tools/Cook/PackDependencySet.h"

#include "sw/config/BuildTarget.gen.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

#include <algorithm>

namespace sw
{
    class PackPatchSigner;

    struct PackChunkManifest;
    struct PackConfig;
    struct PackSplitSettings;

    class CookCache;
    class INetSecurityProvider;

    /** @brief 팩 항목의 바이트를 어디서 얻는지입니다. 담을지 판정(`PackCooker::shouldIncludeFile`)도 이것으로 규칙을 고른다. */
    ENUM()
    enum class PackItemSource : uint8
    {
        Source,    ///< 소스 트리의 파일(데이터 상속을 펼치고 참조를 본다 — `readSourceFile`)
        Staged,    ///< 스테이징 산출물(그대로 — `readStagedFile`)
        Generated, ///< 쿠커가 만든 바이트(`AssetPackIndex`)
    };

    /** @brief 쿠킹 끝의 팩 폴더 정리(`PackCooker::removeStalePacks`)가 옛 팩을 찾는 범위입니다. */
    ENUM()
    enum class PackSweepScope : uint8
    {
        WholeFolder,    ///< 팩 폴더의 모든 팩 — 모든 도메인을 굽는 쿠킹
        WrittenDomains, ///< 이번에 쓴 도메인(팩 이름 줄기)의 팩만 — 일부 도메인만 쓰는 쿠킹(`-cook-dlc`)은 굽지 않은 도메인의 팩을 남긴다
    };

    /**
     * @struct PackCooker
     * @brief 팩 쿠킹입니다. 파일 머리말 참고.
     */
    REFLECT( DevReflect )
    struct PackCooker
    {
        REFLECT_BODY( DevReflect );
        /** @struct CookParams @brief 팩 쿠킹 한 번의 입력입니다. 모두 필수입니다. 게임 팩은 고른 게임의 `Content/game/<게임>/resource/` 하나다. */
        struct CookParams
        {
            AbsolutePath   _projectRoot;                      ///< 저장소 루트의 절대 경로 — 참조 칸 표(`AssetReferenceFields::kConfigFile` · `kGeneratedFile`)를 읽는다
            AbsolutePath   _contentRoot;                      ///< `Content/` 의 절대 경로
            AbsolutePath   _cookedDir;                        ///< 씬 · 프리팹 · 레지스트리 쿠킹 산출물의 스테이징 루트(`--cooked-dir`)
            AbsolutePath   _packOutputDir;                    ///< 팩을 쓸 폴더(`--pack-dir`)
            string         _shaderFolder;                     ///< 담을 셰이더 바이너리 폴더(`dx12` 등, 쿠킹 표의 `shader_folder`)
            string         _platformID;                       ///< 팩을 굽는 대상 플랫폼(`--cook-platform`, 주지 않으면 이 빌드의 것, 소문자) — 담을 텍스처 변형과 플랫폼 전용 파일을 고른다
            vector<string> _listStoredExtension;              ///< 압축하지 않고 담는 확장자(`PackStorageSettings` — 모드 팩 빌더와 같은 파일)
            vector<string> _listSearchPriority;               ///< 도메인의 검색 차례(`EngineConfig._assetSearch._listAssetSearchPriority`) — 팩의 마운트 우선순위가 된다(`AssetSearchOrder`)
            BuildTarget    _buildTarget{ BuildTarget::Game }; ///< 빌드 타깃 — 그 타깃이 빼는 종류를 팩에 넣지 않는다(Game 은 빼지 않는다). 이름이 작업 키 · 스테이징 폴더에 든다
            bool           _bIncludeAutomation{ false };      ///< 자동화 콘텐츠(시나리오)를 담는가. 쿠킹하는 구성에 자동화 실행기가 있으면 참
            /**
             * @brief 청크 목록에 적을 팩 SHA-256 · 색인 요약을 세고, 미루는 청크 팩의 블록 해시 표를 쓰는 제공자입니다.
             * @details 미루는 청크가 있는데 비어 있으면 목록을 만들지 않고 쿠킹 오류다(요약 없는 목록으로 대신하지 않는다). 기동 필수 팩은 표를 쓰지 않는다.
             */
            INetSecurityProvider* _pDigestProvider{ nullptr };
            /** @brief 선택. 있으면 청크 목록마다 분리 서명 항목(`PackChunkManifest::kSignatureEntryName`)을 함께 담는다. 패치 목록과 같은 서명자다(`-patch-sign-key`). 부르는 쪽이 쿠킹이 끝날 때까지 든다. */
            const PackPatchSigner* _pSigner{ nullptr };
            /**
             * @brief 셰이더 쿠킹 요청이 만드는 바이너리 → 그 원본 셰이더와 출처 묶음입니다(`PackShaderBinaryMap`) — 위 층(렌더러의 요청 수집, `ShaderCookRequest::_listOrigin`)이 채운다.
             *        셰이더가 없는 구성(전용 서버)은 비어 있다. 원본이 쓰이지 않는 바이너리는 팩에 싣지 않는다(`PackStagedSelection`). 요청 밖 바이너리(스탬프 · 반사 목록)는 싣는다.
             * @details 출처 묶음 하나의 에셋 id 가 모두 닿았는데(빈 묶음은 늘) 원본이 닿지 않아 팩에서 버리는 것은 경고(`PackCooker.PackCookDroppedRequestedShader`)다 — 런타임이 찾을 셰이더가
             *          팩에 없다. 닿지 않은 출처만 요청한 것(쓰지 않는 개발 파이프라인)은 정보 줄이다. 원본이 닿아도 출처가 하나도 닿지 않은 변형은 싣지 않는다(`isStrippedShaderVariant`).
             */
            PackShaderBinaryMap _mapRequestedShaderBinary;
            /**
             * @brief 비지 않으면 이 이름의 DLC(`dlc/<이름>` 과 그 개발 전용 팩)의 팩만 씁니다(`-cook-dlc`). 없는 이름이면 오류다.
             * @details 고르기 · 검사 · 청크 계획은 전체 쿠킹과 같다 — 쓰는 도메인만 줄어 본편 팩과 어긋나지 않는다. 굽지 않은 도메인의 팩은 지우지 않는다.
             */
            string _onlyDLC;
            /**
             * @brief 선택(`-dlc-base`). `_onlyDLC` 와 함께만 준다 — 출시한 본편 빌드의 내용 목록(`-pack-build` 로 구운 `base.packbuild`)이고, 그 DLC 가 쓰는 본편 에셋 · 본편 팩의 셰이더 변형이 모두 거기 있어야 한다.
             * @details 비면 지금 소스로 구운 본편하고만 견준다(개발 쿠킹에는 출시본이 없다). 판정은 `PackDependencySet::validateReleasedBaseGame` · `PackCooker::findMissingReleasedShaderVariants` 다.
             */
            AbsolutePath _releasedBaseRecordPath;
        };

        /** @struct SplitEntry @brief 나누기(`PackCooker::splitIntoParts`)의 입력 한 줄 — 도메인 기준 경로와 디스크의 원본 크기입니다(팩 안 크기는 나누기가 어림한다). */
        struct SplitEntry
        {
            string _relativePath;
            uint64 _sizeBytes{ 0 };
        };

        /** @struct Part @brief 도메인 팩 하나의 몫입니다 — 청크(빈 글이면 기본) · 번호와 담을 항목의 경로 해시(오름차순). */
        struct Part
        {
            string         _chunk;
            uint32         _number{ 0 };
            uint64         _packBytes{ 0 }; ///< 이 몫의 팩 크기 어림(항목마다 섹터로 올린 페이로드 + 색인 줄 — `PackCooker::estimateEntryPackBytes`)
            vector<uint64> _listPathHash;   ///< 오름차순

            /** @brief 이 몫이 도메인의 첫 팩(기본 청크 0 번 — 정체성 색인을 담는다)인지입니다. */
            bool isFirstPack() const { return _chunk.empty() && _number == 0; }
            /** @brief @p pathHash 항목이 이 몫인지입니다(이진 탐색). */
            bool contains( uint64 pathHash ) const { return std::binary_search( _listPathHash.begin(), _listPathHash.end(), pathHash ); }
        };

        /**
         * @brief 도메인 팩의 항목 @p listEntry 를 청크 규칙과 크기 한도(@p split)로 팩 몫들로 나눕니다. 결과는 기본 청크가 먼저이고 기본 청크 0 번은 늘 있다(빈 도메인도 첫 팩이 있다).
         * @details 청크는 규칙 순서대로 처음 맞는 패턴의 것, 아무것도 맞지 않으면 기본이다. 청크 안에서 경로 해시 순으로 놓고 합이 한도를 넘기 전에 다음 번호로 넘긴다 —
         *          같은 입력이면 순서와 상관없이 같은 몫이고, 항목 하나가 한도보다 크면 그 항목만 든 몫이 된다.
         *          @p mapAssignedChunk(도메인 기준 경로 → 씬 청크 — `PackSceneChunkPlan`)는 패턴 청크에 맞지 않는 항목의 청크다. 씬 청크는 패턴 청크 뒤에 이름순으로 온다.
         * @return 청크 이름이 비었거나 파일 이름에 쓸 수 없는 글자(글자 · 숫자 · `_` · `-` 밖)이거나 겹치면(씬 청크와 패턴 청크 포함) 오류입니다.
         */
        [[nodiscard]] static expected<vector<Part>> splitIntoParts( const vector<SplitEntry>& listEntry, const PackSplitSettings& split, const unordered_map<string, string>& mapAssignedChunk );
        /** @brief 합친 목록 @p manifest 에서 도메인 @p domain 의 몫(이름이 `<도메인 줄기>.` 로 시작하는 청크와 그 도메인의 씬)만 고른 목록입니다. */
        static PackChunkManifest makeDomainChunkManifest( const PackChunkManifest& manifest, string_view domain );
        /**
         * @brief 도메인 기본 팩에 담을 청크 목록 바이트와, @p pSigner 가 있으면 그 바이트의 서명(16 진)을 만듭니다. 서명자가 없으면 @p outSignatureHex 는 빕니다.
         * @return 서명하지 못하면 이유를 남기고 false 입니다.
         */
        [[nodiscard]] static bool tryMakeChunkManifestBytes( const PackChunkManifest& manifest, const PackPatchSigner* pSigner, vector<uint8>& outBytes, string& outSignatureHex );
        /**
         * @brief 바이너리 @p assetID 를 요청한 출처 묶음(`CookParams::_mapRequestedShaderBinary`) 가운데 에셋이 모두 @p uniqueIncluded 에 든 것이 있으면 true 입니다(빈 묶음은 늘 든다).
         * @details 참이면 팩이 그 바이너리를 버릴 때 경고다 — 닿은 파이프라인 · 머티리얼이 쓰는데 원본 셰이더가 리치에서 빠졌다(참조 칸 표의 빈틈).
         */
        [[nodiscard]] static bool isRequestedByReachedOrigin( const PackShaderBinaryMap& mapRequested, const unordered_set<string>& uniqueIncluded, const string& assetID );
        /**
         * @brief 셰이더 변형 스트리핑입니다. 바이너리 @p assetID 가 쿠킹 요청에 들었는데 그 출처 묶음이 하나도 다 닿지 않았으면 true 이고, 원본 셰이더가 닿아도 팩에 싣지 않는다.
         * @details 유니티 variant stripping(쓰지 않는 shader_feature 변형을 빌드에서 뺀다) · 언리얼 셰이더 라이브러리(쿠킹한 머티리얼의 셰이더 맵만 싣는다)와 같은 자리다.
         *          출처(파이프라인 XML · 머티리얼)가 팩에 없으면 런타임이 그 조합을 만들 수 없으므로 버려도 그림이 빠지지 않는다. 요청 밖 바이너리는 여기서 가르지 않는다(원본 규칙 그대로).
         */
        [[nodiscard]] static bool isStrippedShaderVariant( const PackShaderBinaryMap& mapRequested, const unordered_set<string>& uniqueIncluded, const string& assetID );
        /**
         * @brief 본편 도메인의 셰이더 바이너리 @p binaryID 를 본편 팩 대신 싣는 DLC 도메인(`dlc/<이름>`, 정렬)입니다. 본편만의 닿음(@p uniqueBaseIncluded)이 요청하거나 닿은 출처가 없으면 빈 목록이다(본편 팩의 몫이거나 싣지 않는다).
         * @details 본편 셰이더의 변형을 DLC 의 머티리얼 · 파이프라인만 쓰면 본편 팩은 DLC 가 없을 때와 같아야 하고, 그 DLC 를 산 플레이어는 변형을 받아야 한다. 닿은 출처 묶음에 에셋을 둔 DLC 의 팩이
         *          그 변형을 전체 경로(`engine/shaders/bin/dx12/<파일>`)로 싣는다 — 런타임은 전체 경로를 붙은 모든 팩에서 먼저 찾는다(`PackManager`). 리플렉션은 DLC 팩의 덧붙임 매니페스트가 나른다
         *          (`ShaderReflectionLibrary::makeDLCManifestFileName`). 언리얼이 DLC 머티리얼의 셰이더 맵을 DLC 의 셰이더 라이브러리에 싣고, 유니티가 번들마다 그 번들이 쓰는 변형을 싣는 자리다(기억에 의존).
         * @param uniqueIncluded 뿌리 전부의 닿음
         */
        [[nodiscard]] static vector<string> findShaderVariantDLCs( const PackShaderBinaryMap& mapRequested, const unordered_set<string>& uniqueIncluded, const unordered_set<string>& uniqueBaseIncluded, const string& binaryID );
        /**
         * @brief DLC @p dlcDomain 이 쓰는 본편 팩의 셰이더 변형(닿은 출처 묶음에 그 DLC 의 에셋이 있고 본편도 요청하는 것) 가운데 출시한 본편 빌드의 내용 목록 @p listReleasedEntry 에 없는 바이너리 id(정렬)입니다.
         * @details DLC 만 요청한 변형은 그 DLC 팩이 싣는다(`findShaderVariantDLCs`). 여기는 출시 뒤에 본편이 새로 싣게 된 변형을 DLC 가 함께 쓰는 경우다 — 그 본편을 받지 않은 플레이어에게는 없다.
         */
        [[nodiscard]] static vector<string> findMissingReleasedShaderVariants( const PackShaderBinaryMap& mapRequested, const unordered_set<string>& uniqueIncluded, const unordered_set<string>& uniqueBaseIncluded,
                                                                               string_view dlcDomain, const vector<PackContentEntry>& listReleasedEntry );

        /**
         * @brief 도메인 기준 경로 @p relativePath 를 팩에 담을지 판정합니다. 빌드 타깃이 빼는 종류와 다른 백엔드의 셰이더 바이너리는 어느 출처든 뺀다.
         * @details 원본(`PackItemSource::Source`)만 @p config 의 제외 규칙(폴더 · 패턴 · 임포트 원본 · 셰이더 원본 글)을 더 본다. 산출물(스테이징 · 생성)은 쿠커가 고른 결과라 다시 거르지 않는다.
         *          셰이더 쿠킹본도 스테이징에 있다(`<쿠킹 폴더>/<도메인>/shaders/bin/<백엔드>`, 쿠커는 모든 백엔드를 굽는다). 출처만 다른 판정 둘을 입구 하나에 둔다(언리얼 쿠커의 패키지 필터 하나 자리).
         * @param shaderFolder 담을 셰이더 바이너리 폴더 — 다른 백엔드의 `shaders/bin/<폴더>` 는 뺀다
         * @param buildTarget 빌드 타깃 — 그 타깃이 빼는 에셋 종류는 뺀다(Game 은 빼지 않는다)
         */
        static bool shouldIncludeFile( string_view relativePath, PackItemSource source, const PackConfig& config, string_view shaderFolder, BuildTarget buildTarget );

        /**
         * @brief 모든 도메인의 팩을 베이크합니다.
         * @param outPackCount 쓰거나 기록에서 다시 쓴 팩 수입니다.
         * @return 팩 하나라도 실패하면(이유는 오류로 남긴다) false 입니다. 굽을 도메인이 하나도 없어도 false 입니다.
         */
        [[nodiscard]] static bool cookAllPacks( const PackConfig& config, const CookParams& params, const CookCache& cookCache, uint32& outPackCount );
        /**
         * @brief `cookAllPacks` 가 같은 @p config · @p params 로 담을 원본의 에셋 id(정규화)를 @p outUniqueReached 에 채웁니다. 빠진 참조 · 도메인 없음은 오류를 남기고 false 입니다.
         * @details 셰이더 굽기가 출처가 닿지 않은 변형을 굽지 않도록 쿠킹 세션 앞에서 부른다(`ShaderCookRequest::isAnyOriginReached` — 팩의 `isStrippedShaderVariant` 와 같은 판정).
         *          고르기와 같은 입력 · 같은 그래프 걷기라 팩 단계가 다시 걸어도 같은 집합이다. 언리얼 쿠커가 쿠킹할 패키지를 먼저 모으고 그 머티리얼의 셰이더 맵만 컴파일하는 자리다.
         *          `_packOutputDir` · `_cookedDir` · `_mapRequestedShaderBinary` 는 보지 않는다.
         */
        [[nodiscard]] static bool collectReachedAssets( const PackConfig& config, const CookParams& params, unordered_set<string>& outUniqueReached );

    private:
        /**
         * @brief 도메인(`engine` · `common` · `game`)의 팩 파일 이름입니다. 도메인은 이름이 아니라 팩 안(마운트 도메인)에 적는다. 놓는 하위 폴더는 `PackFolderLayout` 이다.
         * @details 기본 청크의 0 번은 `<도메인>.pack`(`engine.pack` · `game.pack` — 배포 스크립트 · 도구가 아는 이름 그대로), 그 뒤 번호는 `<도메인>.<번호>.pack`,
         *          이름 붙은 청크는 `<도메인>.<청크>.<번호>.pack` 이다(언리얼 IoStore 의 청크 컨테이너 이름 자리).
         */
        FUNCTION( TestCallable )
        static string makePackFileName( string_view domain, string_view chunk = {}, uint32 number = 0 );
        /**
         * @brief 팩 폴더 @p packOutputDir 에서 이번 쿠킹이 쓰지 않은 팩(@p listWrittenPath 밖의 `.pack`)을 지우고, 파일이 하나도 없는 하위 폴더도 지웁니다.
         * @details 팩 폴더는 쿠커의 산출 폴더다(언리얼 스테이징이 목록 밖 파일을 지우는 자리). 남는 옛 팩은 셋이다: 지난 쿠킹이 더 잘게 나눈 형제 팩(마운트가 같은 도메인의 겹침으로 거절한다),
         *          굽지 않게 된 도메인의 팩(지운 게임 · 이 구성이 빼는 자동화 전용 팩 — 런타임이 도메인 폴더의 팩을 모두 읽다 거절한다), 옛 배치의 팩(팩 폴더 바로 아래 — 읽히지 않고 자리만 차지한다).
         *          팩이 아닌 파일(빌드 기록 · 굽기 기록 · 패치 목록)은 건드리지 않는다. 지우기 전에 둘을 본다.
         *          - 소유 증거: 지난 쿠킹이 이 폴더에 남긴 빌드 기록(`PackBuildRecord::kFileName`)을 읽는다. 없으면 쿠커가 쓰던 폴더인지 알 수 없어 아무것도 지우지 않는다.
         *          - 가두기: 지울 자리마다 글과 링크를 푼 실제 자리가 팩 폴더 아래여야 하고(`FileWriteTarget::isUnder`), 판정한 그 값으로 지운다. 밖이면 지우지 않고 실패다.
         * @param listWrittenPath 이번 쿠킹이 쓰거나 기록에서 다시 쓴 팩(팩 폴더 기준 `<하위 폴더>/<팩>`)입니다. 비면 아무것도 지우지 않습니다.
         * @return 훑지 못했거나 지우지 못한 것이 있으면 false 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool removeStalePacks( const AbsolutePath& packOutputDir, const vector<string>& listWrittenPath, PackSweepScope scope );
        /** @brief 항목과 상관없는 팩 하나의 고정 크기 어림입니다 — 헤더와 FAT 앞의 섹터 정렬 빈자리. 한도에서 먼저 뺀다. */
        FUNCTION( TestCallable )
        static uint64 estimateFixedPackBytes();
        /**
         * @brief 팩 하나의 쿠킹 기록 id(`packs/<타깃>/<스테이징 해시>/<팩 이름>`)입니다.
         * @details 기록 자리(`<프로젝트>/build/Cache/CookRecord`)는 프리셋이 함께 쓰는데 팩의 입력인 스테이징(`--cooked-dir`)은 프리셋마다 다르다 — 스테이징마다 기록을 따로 둔다.
         *          나눠 쓰면 다른 프리셋의 기록이 새것이라 이 스테이징을 보지 않고 그 팩을 DDC 에서 되살렸다(첫 배포 굽기의 빠진 layer_bake).
         */
        FUNCTION( TestCallable )
        static string makeRecordID( string_view target, string_view cookedDir, string_view packName );
    };
} // namespace sw
