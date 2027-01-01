#include "pch.h"

#include "Dev/Tools/Cook/PackCooker.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/File/FileWriteTarget.h"
#include "Core/File/PathUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Path/PathRules.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Stopwatch.h"

#include "Dev/Tools/Asset/AssetImportRules.h"
#include "Dev/Tools/Asset/AssetReferenceFields.h"
#include "Dev/Tools/Cook/CookCache.h"
#include "Dev/Tools/Cook/CookSourceRules.h"
#include "Dev/Tools/Cook/DataCatalogKeyTable.h"
#include "Dev/Tools/Cook/Interface/PackConfig.h"
#include "Dev/Tools/Cook/PackDependencySet.h"
#include "Dev/Tools/Cook/PackPatchBuilder.h"
#include "Dev/Tools/Cook/PackSceneChunkPlan.h"
#include "Dev/Tools/Cook/ShaderCookRequest.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetIdentityProjectRules.h"
#include "Engine/Data/Asset/AssetPackIndex.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetSearchOrder.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Content/Pack/AssetCookRoot.h"
#include "Engine/Data/Content/Pack/PackChunkManifest.h"
#include "Engine/Data/Content/Pack/PackEntryStorageRule.h"
#include "Engine/Data/Content/Pack/PackHeader.h"
#include "Engine/Data/Content/Pack/PackPatchManifest.h"
#include "Engine/Data/Content/Pack/PackReader.h"
#include "Engine/Data/Content/Pack/PackStreamWriter.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/Data/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Data/Serialization/Reference/AssetIOPolicy.h"
#include "Engine/Data/Serialization/Reference/AssetIdentityRules.h"
#include "Engine/Data/Serialization/Serializer/JSONSerializer.h"
#include "Engine/Data/Serialization/XML/XMLBinary.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Rendering/Graphics/Core/ShaderSourceAsset.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialTagIndex.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderCooker.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderSourceResolver.h"
#include "Engine/Rendering/Graphics/Shader/Reflection/ShaderReflectionLibrary.h"
#include "Engine/Rendering/Graphics/Texture/TextureFormatFamily.h"
#include "Engine/System/Config/ConfigReader.h"
#include "Engine/System/Config/EngineConfig.h"
#include "Engine/System/Config/GameConfig.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/System/Config/RHIBackend.h"

#include "sw/config/ConfigConstants.h"
#include "sw/config/CookContract.gen.h"
#include "sw/config/XMLCatalogRoots.gen.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct PackCookerInternal
        {
            /**
             * @brief 폴더 @p folder 를 훑은 목록의 파일 @p absPath 를 그 폴더 기준 경로로 바꿉니다. 못 바꾸면 오류를 남기고 false 입니다.
             * @details 목록은 그 폴더 아래에서 나왔으므로 못 바꾸는 것은 폴더 글이 잘못된 때다(`..` 구간 — 포함 판정이 밖으로 본다). 조용히 넘기면
             *          `--cooked-dir=../Intermediate/Cook/Cooked` 의 스테이징(셰이더 바이너리 · 번역 표)이 팩에서 통째로 빠지고 `-cooked-content` 실행에서야 드러난다.
             */
            [[nodiscard]] static bool tryMakeListedRelativePath( const string& folder, const string& absPath, string& outRelativePath )
            {
                if ( PathUtil::tryMakePathUnderRoot( folder, absPath, outRelativePath ) )
                    return true;
                SW_LOG_ERROR_ID( "PackCooker.ListedFileOutsideFolder", "Pack cook: listed file '%#' is not under its folder '%#' (a '..' segment?) - no pack is written", absPath, folder );
                return false;
            }

            /** @brief 팩에서 뺀 셰이더 바이너리 가운데 로그 줄에 이름을 적는 수입니다. */
            static constexpr uint32 kDroppedShaderNameCount = 5;

            /** @brief 팩에서 뺀 셰이더 바이너리의 수와 처음 몇 이름입니다(로그 한 줄). */
            struct DroppedShaderList
            {
                uint32 _count{ 0 };
                string _names{};

                void add( const string& relativePath )
                {
                    if ( _count < kDroppedShaderNameCount )
                    {
                        if ( _count != 0 )
                            _names += ", ";
                        _names += relativePath;
                    }
                    ++_count;
                }
            };

            /** @brief 팩 쿠킹 전체의 단계별 시간입니다(요약 로그). 팩 여럿이 더해 가고, 단계는 한 스레드에서 차례로 돌므로 합이 곧 그 단계에 쓴 시간이다. */
            struct PackCookTiming
            {
                PackWriteStats _write;          ///< 압축 · 배치 · 파일 쓰기(`PackStreamWriter`)
                int64          _readNanos{ 0 }; ///< 원본 · 스테이징 파일 읽기
            };

            /** @brief 팩에 담을 항목 하나입니다. 모두 모아 경로 해시 순으로 세운 뒤 하나씩 읽어 스트림 쓰기에 넘긴다(팩 전체를 한 번에 들지 않는다). */
            struct PackItem
            {
                uint64        _pathHash{ 0 };
                string        _relativePath;
                AbsolutePath  _absPath;           ///< 이 항목의 원본 파일 — 정체성(GUID)은 여기서 읽는다
                AbsolutePath  _contentPath;       ///< 팩에 담을 바이트의 파일. 대상 플랫폼의 전용 파일(`PackSourceFile::_contentPath`)이나 텍스처 변형(`PackSelection::_mapSlotSuffix`)이 원본 자리를 채우면 `_absPath` 와 다르다
                vector<uint8> _listGeneratedByte; ///< `Generated` 의 바이트
                /// 스테이징의 셰이더 리플렉션 매니페스트에서 고를 키(바이너리 파일 이름)입니다. 비면 파일 그대로 담는다(`assignDLCShaderVariants` 만 채운다).
                vector<string>                     _listManifestKey;
                PackItemSource                     _source{ PackItemSource::Source };
                ShaderReflectionLibrary::KeyFilter _manifestFilter{ ShaderReflectionLibrary::KeyFilter::Drop }; ///< 본편 팩의 매니페스트는 그 키를 빼고(`Drop`) DLC 팩의 덧붙임 매니페스트는 그 키만 남긴다(`Keep`)
            };

            /** @brief 고르기 결과입니다 — 담을 원본 id, 닿았지만 제외 규칙이 뺀 원본 id(모두 정규화한 에셋 id), 스테이징 산출물의 고르기입니다. */
            struct PackSelection
            {
                unordered_set<string>                  _uniqueIncluded;
                unordered_set<string>                  _uniqueReferencedExcluded;
                optional<unordered_set<string>>        _uniqueBaseIncluded; ///< 본편만의 닿음(`PackDependencySet::validateBaseGame`). DLC 가 없는 쿠킹은 없다 — 본편 팩과 DLC 팩이 셰이더 변형을 나눠 싣는 근거다
                unordered_map<string, string>          _mapSlotSuffix;      ///< 원본 id → 팩에서 그 원본 자리를 채우는 텍스처 변형의 접미사(`TexturePackPlan`, 데스크톱 · 웹은 비어 있다)
                unordered_set<string>                  _uniquePlatformFile; ///< 대상 플랫폼의 전용 파일이 덮은 원본 id(모든 도메인)
                PackStagedSelection                    _staged;
                vector<PackSceneChunkPlan::Dependency> _listSceneReach;    ///< 씬 청크로 미룬 씬마다의 닿음(`PackSplitSettings::_listScenePattern` 이 비면 빈 목록)
                PackSceneChunkPlan                     _scenePlan;         ///< 기동 필수가 아닌 에셋의 청크
                vector<vector<string>>                 _listGameLayerRoot; ///< 굽는 게임마다의 덮어쓰기 층 뿌리(`PackEngineSettings::_listAssetLayer` — 정규화, 아래 층이 먼저)
                unordered_map<string, string>          _mapStemChunk;      ///< `<폴더 id>/<줄기>` → 청크 — 스테이징 산출물(씬 쿠킹본 · 프리로드 목록)이 원본의 청크를 따른다
            };

            /**
             * @brief 굽는 게임 팩(정규화한 루트) → 그 게임이 싣는 팩 목록입니다. 규칙 합치기(`mergeGameCookRules`)가 게임마다 한 번 읽고 고르기(`collectLayerRoots`)가 그대로 쓴다.
             * @details 엔진의 목록 캐시(`ContentPackList::loadCached`)는 쓰지 않는다 — 쿠커는 그때의 매니페스트를 읽는다. 리치 그래프는 쿠킹 입력 입구(`PackDependencySet::Graph::ISource`)로 따로 읽는다.
             */
            using GamePackLists = unordered_map<string, ContentPackList>;

            /** @brief 고르기가 글을 읽는 디스크 입구입니다. 읽기는 `AssetIO::readBinaryFile` 이라 고르기 범위(`PackDependency`)가 받아 준다(그 범위의 기록은 쓰지 않는다). */
            class PackDiskDependencySource final : public PackDependencySet::Graph::ISource
            {
            public:
                unordered_map<string, AbsolutePath> _mapAbsolutePath; ///< 에셋 id → 디스크 절대 경로(리눅스는 대소문자를 가린다 — 정규화한 id 로 열지 않는다)

                bool readText( const string& assetID, string& outText ) const override
                {
                    const auto itPath = _mapAbsolutePath.find( assetID );
                    if ( itPath == _mapAbsolutePath.end() )
                        return false;
                    vector<uint8> bytes;
                    if ( AssetIO::readBinaryFile( itPath->second, bytes ) == false )
                        return false;
                    outText = string( StringUtil::viewBytes( bytes ) );
                    return true;
                }

                bool tryGetAssetID( const AssetGUID& guid, string& outAssetID ) const override
                {
                    // 쿠커는 원본 콘텐츠를 굽는다 — 기동이 지은 원본 색인(`AssetManager::ContentMount::tryMakeBaseIndexLayers`)이 GUID 의 자리다.
                    optional<string> assetID = AssetIndex::resolve( guid );
                    if ( assetID.has_value() == false )
                        return false;
                    outAssetID = PathUtil::normalizePath( *assetID ).str();
                    return true;
                }
            };

            /** @brief 도메인 하나의 후보 파일(정규화 id · 절대 경로)입니다. 요약 로그가 담은 수 · 크기를 센다. */
            struct PackCandidateFile
            {
                string       _assetID;
                AbsolutePath _absolutePath;
            };
            struct PackDomainCandidates
            {
                string                    _domain;
                vector<PackCandidateFile> _listFile;     ///< 담을 수 있는 원본
                vector<string>            _listExisting; ///< 있는 모든 원본(제외 규칙이 뺀 것 포함) — 스테이징 산출물의 원본 표를 만든다
            };

            /** @brief 도메인 팩에 담길 수 있는 원본 파일 하나입니다(사람이 적는 에셋과 그 자리의 임포트 산출물). */
            struct PackSourceFile
            {
                string       _assetID;     ///< 정규화한 에셋 id
                string       _pathInPack;  ///< 팩 항목 경로(`AssetPaths::findUnderDomain`)
                string       _domainPath;  ///< 제외 규칙이 보는 도메인 안 자리(팩 항목 경로와 같다)
                AbsolutePath _absPath;     ///< 기본 파일
                AbsolutePath _contentPath; ///< 내용을 읽을 파일. 대상 플랫폼의 전용 파일이 있으면 그것, 아니면 `_absPath`
            };

            /**
             * @brief 도메인 @p domain 의 원본 파일을 @p outList 에 모읍니다. 고르기(`loadReachInputs`)와 팩 목록(`collectDomainItems`)이 같은 목록을 본다.
             * @details 목록은 `CookJob::collectFiles` 로 읽어 작업 안이면 그 입력이 된다. 전용 파일의 목록은 설정 해시(`computeSelectionHash`)에 든다.
             * @return 목록을 끝까지 못 읽었거나 기본 파일이 없는 플랫폼 전용 파일이 있으면 이유를 남기고 false 입니다.
             */
            [[nodiscard]] static bool collectDomainSources( const PackCooker::CookParams& params, const string& domain, vector<PackSourceFile>& outList )
            {
                const AbsolutePath               domainDir = AssetPaths::joinContentPath( params._contentRoot, domain );
                vector<AbsolutePath>             listFile;
                vector<AssetPaths::PlatformFile> listPlatformFile;
                if ( CookJob::collectFiles( domainDir, "", listFile ) == false || AssetPaths::collectPlatformFiles( params._contentRoot, params._platformID, domain, listPlatformFile ) == false )
                    return false;
                unordered_map<string, AbsolutePath> mapPlatformPath;
                for ( AssetPaths::PlatformFile& file : listPlatformFile )
                {
                    mapPlatformPath.emplace( std::move( file._assetID ), std::move( file._path ) );
                }
                for ( const AbsolutePath& absPath : listFile )
                {
                    string relativePath;
                    if ( tryMakeListedRelativePath( domainDir.str(), absPath.str(), relativePath ) == false )
                        return false;
                    string       assetID      = AssetPaths::makeAssetID( domain, relativePath );
                    const auto   platformIter = mapPlatformPath.find( assetID );
                    AbsolutePath contentPath  = platformIter != mapPlatformPath.end() ? platformIter->second : absPath;
                    outList.push_back( PackSourceFile{ std::move( assetID ), relativePath, relativePath, absPath, std::move( contentPath ) } );
                }
                return true;
            }

            /** @brief 원본 파일 하나가 팩에 담길 수 있는지(제외 규칙 · 낡은 쿠킹본이 아닌지)입니다. 고르기의 후보 판정이다. */
            static bool isPackableSource( string_view relativePath, const PackConfig& config, const PackCooker::CookParams& params )
            {
                return PackCooker::shouldIncludeFile( relativePath, PackItemSource::Source, config, params._shaderFolder, params._buildTarget ) && CookSourceRules::isCookedOutput( relativePath ) == false;
            }

            /** @brief 원소 @p node 나 그 아래에 조건(`_when`)이 있으면 true 입니다. 주석 · 글에 적힌 이름은 조건이 아니다. */
            [[nodiscard]] static bool hasCondition( const XMLNode& node )
            {
                if ( node.isNamed( DataInheritance::kWhenElement ) )
                    return true;
                for ( const XMLNode child : node.children() )
                {
                    if ( hasCondition( child ) )
                        return true;
                }
                return false;
            }

            /** @brief @p assetID 가 굽는 게임의 덮어쓰기 층 파일(`<층 뿌리>/<에셋 id>`)이면 true 입니다. 층은 원본과의 차이라 혼자서는 완전한 문서가 아니다. */
            [[nodiscard]] static bool isLayerFile( const PackSelection& selection, string_view assetID )
            {
                for ( const vector<string>& listRoot : selection._listGameLayerRoot )
                {
                    for ( const string& root : listRoot )
                    {
                        if ( AssetPaths::isUnderDomain( assetID, root ) )
                            return true;
                    }
                }
                return false;
            }

            /** @brief 쿠킹 축 조건만 풉니다(층 글 — 부모는 읽을 때 얹힌다). */
            [[nodiscard]] static bool resolveCookConditions( string& inoutText, string_view id )
            {
                string         resolvedText;
                bool           bResolved = false;
                vector<string> listLoadTag;
                if ( AssetComposer::tryResolveConditions( inoutText, id, AssetTagTiming::Cook, engine::EngineScopeUtil::getSubsystem<AssetTags>().capture(), resolvedText, bResolved, listLoadTag ) == false )
                    return false;
                if ( bResolved )
                    inoutText = std::move( resolvedText );
                return true;
            }

            /**
             * @brief 굽는 게임(@p listGameDomain — 게임 프리셋의 팩 루트, 정규화)마다 팩 설정의 덮어쓰기 층 뿌리를 읽습니다 — 런타임이 기동 때 읽는 그 값(`PackEngineSettings`)이다.
             * @details 게임 설정 줄은 규칙 합치기가 읽어 둔 팩 목록(@p gamePackLists)에서 찾는다. 목록이 없는 게임은 오류다.
             */
            [[nodiscard]] static bool collectLayerRoots( const vector<string>& listGameDomain, const GamePackLists& gamePackLists, vector<vector<string>>& outListGameLayerRoot )
            {
                for ( const string& domain : listGameDomain )
                {
                    const auto found = gamePackLists.find( domain );
                    if ( found == gamePackLists.end() )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.GamePackListNotRead", "Pack cook: the packs of game '%#' were not listed before the selection", domain );
                        return false;
                    }
                    const expected<string> settingsPath = found->second.resolveType( constant::path::kGameSettingsType, {} );
                    if ( settingsPath.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.PackSettingsNotDeclared", "Pack cook: game pack '%#' has no settings file in its manifest - %#", domain, settingsPath.error() );
                        return false;
                    }
                    const AssetID      settingsID{ *settingsPath };
                    string             text;
                    PackEngineSettings settings;
                    if ( AssetIO::readTextAsset( settingsID, text ) == false || settings.loadFromDetachedText( text, settingsID.view() ) == false )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.PackSettingsUnreadable", "Pack cook: '%#' could not be read - the asset layers of '%#' are unknown", settingsID.view(), domain );
                        return false;
                    }
                    vector<string>& listRoot = outListGameLayerRoot.emplace_back();
                    for ( const DataPath& root : settings._listAssetLayer )
                    {
                        listRoot.push_back( PathUtil::normalizePath( root.get() ).str() );
                    }
                }
                return true;
            }

            /** @brief 문서 루트 @p root 를 참조 규칙 @p references 로 보고 문제를 출처 이름 @p sourceName 으로 바로 로그로 냅니다. */
            [[nodiscard]] static bool validateReferences( const DataCatalogReferenceRules& references, const XMLNode& root, string_view sourceName )
            {
                ValidationContext issues( sourceName );
                const bool        bValid = references.validateDocument( root, issues );
                (void)issues.report();
                return bValid;
            }

            /**
             * @brief 층이 얹히는 카탈로그를 게임마다 층까지 합쳐 참조 규칙을 봅니다 — 층의 행은 원본의 행을 가리킬 수 있어 층 파일 하나만 보면 답할 수 없다. 깨진 참조가 있으면 false 입니다.
             * @details 합치기는 런타임의 층 단계와 같은 함수(`AssetComposer::mergeLayer`)다. 원본이 굽는 도메인에 없는 층은 경고만 한다(일부 도메인만 굽는 실행).
             */
            [[nodiscard]] static bool validateLayeredCatalogs( const PackCooker::CookParams& params, const PackDiskDependencySource& files, const PackSelection& selection )
            {
                const shared_ptr<const DataCatalogReferenceRules> pReferences = DataCatalogReferenceRules::load();
                if ( pReferences == nullptr )
                    return false;
                const DataCatalogReferenceRules& references = *pReferences;
                DataInheritanceDiskSource        source{ params._contentRoot, params._platformID, engine::EngineScopeUtil::getSubsystem<AssetIOPolicy>().findInheritanceMaxDepth() };
                bool                             bValid = true;
                for ( const vector<string>& listRoot : selection._listGameLayerRoot )
                {
                    unordered_map<string, vector<string>> mapTargetLayer; // 원본 id → 층 파일(아래 층이 먼저)
                    vector<string>                        listTarget;
                    for ( const string& root : listRoot )
                    {
                        for ( const string& assetID : selection._uniqueIncluded )
                        {
                            const string_view underRoot = AssetPaths::findUnderDomain( assetID, root );
                            if ( underRoot.empty() )
                                continue;
                            string          target   = string( underRoot );
                            vector<string>& listFile = mapTargetLayer[target];
                            if ( listFile.empty() )
                                listTarget.push_back( std::move( target ) );
                            listFile.push_back( assetID );
                        }
                    }
                    VectorUtil::sort( listTarget );
                    for ( const string& target : listTarget )
                    {
                        string mergedText;
                        if ( files.readText( target, mergedText ) == false )
                        {
                            SW_LOG_WARNING_ID( "PackCooker.LayerWithoutBase", "Pack cook: layers lie over '%#' but it is not in the cooked domains - their references are not checked", target );
                            continue;
                        }
                        if ( DataCatalogTextFilter::isRootMentioned( references, mergedText ) == false )
                            continue;
                        string flatText;
                        bool   bComposed = false;
                        bool   bMerged   = AssetComposer::forPackCook( source ).compose( mergedText, target, flatText, bComposed );
                        if ( bComposed )
                            mergedText = std::move( flatText );
                        for ( const string& layerID : mapTargetLayer[target] )
                        {
                            string layerText;
                            bMerged = bMerged && files.readText( layerID, layerText ) && resolveCookConditions( layerText, layerID ) &&
                                      AssetComposer::forDocument().mergeLayer( layerText, layerID, target, mergedText );
                        }
                        XMLDocument doc;
                        const bool  bComposedValid = bMerged && doc.parse( mergedText, target ) && validateReferences( references, doc.getRoot(), target );
                        if ( bComposedValid )
                            continue;
                        SW_LOG_ERROR_ID( "PackCooker.BrokenLayeredCatalog", "Pack cook: '%#' with its asset layers (last '%#') does not compose or names ids that are not in it (rules in %#)", target,
                                         mapTargetLayer[target].back(), DataCatalogReferenceRules::kTableAssetID );
                        bValid = false;
                    }
                }
                return bValid;
            }

            /** @brief 고르기 요약입니다 — 도메인마다 담은 파일 수 · 바이트와 후보 수 · 바이트, 그리고 합계(보고 · 크기 추적용). */
            static void logSelection( const vector<PackDomainCandidates>& listCandidate, const PackDependencySet& reach )
            {
                uint64 totalIncludedCount = 0;
                uint64 totalCount         = 0;
                uint64 totalIncludedBytes = 0;
                uint64 totalBytes         = 0;
                for ( const PackDomainCandidates& candidates : listCandidate )
                {
                    uint64 includedCount = 0;
                    uint64 includedBytes = 0;
                    uint64 bytes         = 0;
                    for ( const PackCandidateFile& file : candidates._listFile )
                    {
                        FileStat candidateStat{};
                        (void)FileUtil::tryGetFileStat( file._absolutePath, candidateStat ); // 크기는 요약에만 쓴다 — 읽지 못하는 파일은 팩 쓰기가 오류로 멈춘다
                        bytes += candidateStat._sizeBytes;
                        if ( ContainerUtil::contains( reach._uniqueIncluded, file._assetID ) == false )
                            continue;
                        ++includedCount;
                        includedBytes += candidateStat._sizeBytes;
                    }
                    SW_LOG_INFO_ID( "PackCooker.PackDependencyDomain", "Pack cook reach: %# packs %# of %# files (%# of %# bytes)", candidates._domain, includedCount,
                                    static_cast<uint64>( candidates._listFile.size() ), includedBytes, bytes );
                    totalIncludedCount += includedCount;
                    totalCount += candidates._listFile.size();
                    totalIncludedBytes += includedBytes;
                    totalBytes += bytes;
                }
                SW_LOG_INFO_ID( "PackCooker.PackDependencySummary", "Pack cook reach: %# roots, %# of %# files (%# of %# bytes) across %# domains", reach._rootCount, totalIncludedCount, totalCount,
                                totalIncludedBytes, totalBytes, static_cast<uint64>( listCandidate.size() ) );
            }

            /**
             * @brief 씬 · 프리팹 · 설정의 카탈로그 키 칸(`CatalogKey<Tag>`)이 굽는 모든 도메인의 카탈로그 항목을 가리키는지 봅니다. 없는 항목이 하나라도 있으면 false 입니다.
             * @details 팩 작업은 도메인 · 몫마다 따로 돌아 한 팩만 보면 다른 팩(`common`)의 카탈로그를 볼 수 없다 — 모든 도메인을 한 번에 보는 고르기 작업 안에서 한다.
             *          카탈로그는 펼친 글로 본다(물려받은 항목 · 다른 팩 부모의 항목도 항목이다).
             */
            [[nodiscard]] static bool validateCatalogKeys( const PackCooker::CookParams& params, const PackSelection& selection, const vector<PackDomainCandidates>& listCandidate )
            {
                DataCatalogKeyCheck       check( DataCatalogKeyTable::makeBuilt() );
                DataInheritanceDiskSource source{ params._contentRoot, params._platformID, engine::EngineScopeUtil::getSubsystem<AssetIOPolicy>().findInheritanceMaxDepth() };
                bool                      bRead = true;
                for ( const PackDomainCandidates& candidates : listCandidate )
                {
                    for ( const PackCandidateFile& file : candidates._listFile )
                    {
                        if ( XMLDocument::isDocumentPath( file._assetID ) == false )
                            continue;
                        string text;
                        if ( AssetIO::readTextFile( file._absolutePath, text ) == false || check.isMentioned( text ) == false )
                            continue;
                        // 쿠킹본을 따로 만드는 종류(씬 · 프리팹)는 펼치지 않는다. 그 쿠커가 펼치고, 칸 값은 원문에 적힌 그대로다. 층은 부모(원본)가 읽을 때 정해지므로 적힌 행과 값만 본다.
                        string     flatText;
                        bool       bComposed      = false;
                        const bool bComposeFailed = CookSourceRules::isCookableSource( file._assetID ) == false && isLayerFile( selection, file._assetID ) == false &&
                                                    AssetComposer::forPackCook( source ).compose( text, file._absolutePath.str(), flatText, bComposed ) == false;
                        if ( bComposeFailed )
                        {
                            SW_LOG_ERROR_ID( "PackCooker.CatalogKeyFlattenFailed", "Pack cook: could not flatten '%#' to check catalog keys", file._absolutePath.str() );
                            bRead = false;
                            continue;
                        }
                        XMLDocument doc;
                        if ( doc.parse( bComposed ? string_view{ flatText } : string_view{ text }, file._absolutePath.str() ) )
                            check.addDocument( doc.getRoot(), file._assetID );
                    }
                }
                const bool bValid = check.validate();
                if ( bValid == false )
                    SW_LOG_ERROR_ID( "PackCooker.PackCookBrokenCatalogKey", "Pack cook: catalog key fields name entries that no cooked catalog has - no pack is written" );
                return bRead && bValid;
            }

            /**
             * @brief 쿠킹본을 따로 만드는 원본(씬 · 프리팹)이 쿠킹 때 정할 수 없는 것에 기대는지 봅니다 — 로드 축 조건(`_when` 의 `quality.low` …)과 그 위의 덮어쓰기 층입니다. 하나라도 있으면 false 입니다.
             * @details 쿠킹본은 한 벌이라 읽을 때의 값을 담지 못한다. 그대로 구우면 쿠커 기계의 품질 · 언어가 굳고(조건), 배포본에서 층이 얹히지 않는다 — 개발 실행에서는 둘 다 되므로
             *          배포본에서야 드러난다. 부모 씬 · 넣은 씬 · 중첩 프리팹도 파일마다 여기를 지난다. 쿠킹 축 조건(`platform` · `target`)은 쿠커가 풀어 담는다.
             */
            [[nodiscard]] static bool validateCookedSources( const PackSelection& selection, const vector<PackDomainCandidates>& listCandidate )
            {
                bool bValid = true;
                for ( const PackDomainCandidates& candidates : listCandidate )
                {
                    for ( const PackCandidateFile& file : candidates._listFile )
                    {
                        if ( CookSourceRules::isCookableSource( file._assetID ) == false )
                            continue;
                        if ( isLayerFile( selection, file._assetID ) )
                        {
                            SW_LOG_ERROR_ID( "PackCooker.LayerOverCookedSource", "Pack cook: '%#' is an asset layer over a scene or prefab - a cooked build reads the cooked copy and never applies it", file._assetID );
                            bValid = false;
                            continue;
                        }
                        if ( XMLDocument::isDocumentPath( file._assetID ) == false )
                            continue;
                        string         text;
                        string         resolvedText;
                        bool           bResolved = false;
                        vector<string> listLoadTag;
                        const bool     bRead = AssetIO::readTextFile( file._absolutePath, text ) &&
                                               AssetComposer::tryResolveConditions( text, file._assetID, AssetTagTiming::Load, engine::EngineScopeUtil::getSubsystem<AssetTags>().capture(), resolvedText, bResolved, listLoadTag );
                        if ( bRead && listLoadTag.empty() )
                            continue;
                        if ( bRead )
                        {
                            SW_LOG_ERROR_ID( "PackCooker.LoadConditionInCookedSource", "Pack cook: '%#' has a condition on '%#' that is decided when it is read - the cooked copy would keep this machine's answer", file._assetID,
                                             listLoadTag.front() );
                        }
                        bValid = false;
                    }
                }
                return bValid;
            }

            /** @brief 리치 그래프(`PackDependencySet::Graph`)의 입력입니다. 그래프가 참조로 들므로 그래프보다 오래 산다. */
            struct PackDependencyInputs
            {
                AssetReferenceFields            _properties;
                PackDependencySet::Graph::Files _files;
                PackDiskDependencySource        _source;
                vector<PackDomainCandidates>    _listCandidates;
                unordered_set<string>           _uniquePlatformFile; ///< 대상 플랫폼의 전용 파일이 덮은 원본 id
            };

            /**
             * @brief 굽는 도메인 @p listDomain 의 원본 목록과 참조 칸 표로 리치 그래프의 입력을 채웁니다. 표를 읽지 못하거나 목록을 내지 못하면 false 입니다.
             * @details 팩 고르기(`selectFiles`)와 셰이더 굽기 앞의 리치(`PackCooker::collectReachedAssets`)가 같은 입력을 본다. 쿠킹 세션 안이면 부르는 쪽이 작업 범위를 연다.
             */
            [[nodiscard]] static bool loadReachInputs( const PackConfig& config, const PackCooker::CookParams& params, const vector<string>& listDomain, const GamePackLists& gamePackLists,
                                                       PackDependencyInputs& outInputs )
            {
                // 이 표가 바뀌면 고르는 파일도 바뀌므로 입력이다.
                if ( outInputs._properties.load( params._projectRoot ) == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.ReferenceFieldsUnreadable", "Pack cook: the asset reference fields under %# could not be read - references cannot be followed", params._projectRoot.str() );
                    return false;
                }

                // 게임은 게임 프리셋의 팩 루트다(`mergeGameCookRules` 가 굽는 게임마다 팩 목록을 읽어 @p gamePackLists 에 둔다 — 프리셋을 다시 읽지 않는다).
                // 다른 팩(DLC · 개발 전용 `dev/<도메인>`)은 그 게임이 싣는 팩 목록으로 닿는다(`ContentPackList`).
                for ( const string& domain : listDomain )
                {
                    vector<PackSourceFile> listSource;
                    if ( collectDomainSources( params, domain, listSource ) == false )
                        return false;
                    PackDomainCandidates& candidates = outInputs._listCandidates.emplace_back();
                    candidates._domain               = domain;
                    for ( PackSourceFile& source : listSource )
                    {
                        outInputs._files._uniqueExisting.insert( source._assetID );
                        candidates._listExisting.push_back( source._assetID );
                        if ( isPackableSource( source._domainPath, config, params ) == false )
                            continue;
                        outInputs._files._uniquePackable.insert( source._assetID );
                        outInputs._source._mapAbsolutePath.try_emplace( source._assetID, source._contentPath );
                        if ( source._contentPath.isSamePath( source._absPath ) == false )
                            outInputs._uniquePlatformFile.insert( source._assetID );
                        candidates._listFile.push_back( PackCandidateFile{ std::move( source._assetID ), std::move( source._contentPath ) } );
                    }
                    const PathKey normalized = PathUtil::normalizePath( domain );
                    outInputs._files._listDomain.push_back( normalized.str() );
                    if ( ContainerUtil::contains( gamePackLists, normalized.str() ) )
                        outInputs._files._listGameDomain.push_back( normalized.str() );
                }
                // 굽지 않는 팩(자동화 전용)의 매니페스트도 읽을 수 있어야 게임의 팩 목록(`ContentPackList`)을 짓는다 — 담을 수 있는 파일로는 넣지 않는다.
                for ( const string& domain : AssetPaths::collectProjectDomains( params._contentRoot ) )
                {
                    const string       manifestID   = ContentPackManifest::makeAssetID( domain );
                    const AbsolutePath manifestPath = AssetPaths::findPlatformContentPath( params._contentRoot, params._platformID, manifestID );
                    if ( FileUtil::isRegularFile( manifestPath ) )
                        (void)outInputs._source._mapAbsolutePath.try_emplace( PathUtil::normalizePath( manifestID ).str(), manifestPath );
                }
                PackCookerInternal::appendRoots( outInputs._files._listCodeRoot );
                if ( outInputs._files.collectConfigRoots() == false )
                    return false; // 읽기가 설정 파일 이름과 까닭을 남겼다
                outInputs._files._bIncludeAutomation = params._bIncludeAutomation;
                return collectLayerRoots( outInputs._files._listGameDomain, gamePackLists, outInputs._files._listGameLayerRoot );
            }

            /** @brief 대상 플랫폼의 텍스처 변형 정리(`TextureFormatFamily::tryPlanPlatformPack`)를 닿음 @p inoutReach 에 적용하고, 원본 자리를 채울 접미사를 @p outMapSlotSuffix 에 냅니다. */
            [[nodiscard]] static bool applyPlatformTexturePlan( const PackCooker::CookParams& params, const unordered_set<string>& uniquePlatformFile, PackDependencySet& inoutReach,
                                                                unordered_map<string, string>& outMapSlotSuffix )
            {
                TexturePackPlan plan;
                if ( TextureFormatFamily::tryPlanPlatformPack( engine::EngineScopeUtil::getSubsystem<EngineConfig>()._textureFormats, params._platformID, inoutReach._uniqueIncluded, uniquePlatformFile, plan ) == false )
                    return false;
                for ( const string& assetID : plan._listDropped )
                {
                    inoutReach._uniqueIncluded.erase( assetID );
                }
                outMapSlotSuffix = std::move( plan._mapSlotSuffix );
                if ( plan._listDropped.empty() == false )
                {
                    SW_LOG_INFO_ID( "PackCooker.PlatformTextures", "팩 쿠킹: 플랫폼 '%#' 의 팩에서 텍스처 변형 %# 개를 빼고 원본 자리 %# 개를 변형으로 채운다", params._platformID,
                                    static_cast<uint64>( plan._listDropped.size() ), static_cast<uint64>( outMapSlotSuffix.size() ) );
                }
                return true;
            }

            /**
             * @brief 굽는 모든 도메인을 한 번에 보고 담을 파일을 고릅니다(`PackDependencySet`). 빠진 참조가 있으면 오류를 남기고 false 입니다.
             * @details 작업 범위 하나(`PackDependency`) 안에서 읽는다 — 쿠킹 세션은 작업 밖 읽기를 막는다. 그 범위의 입력은 기록하지 않는다: 고른 결과는 팩마다 설정 해시로 들어가고
             *          담긴 파일은 팩 작업이 다시 읽어 그 작업의 입력이 된다(`computeSelectionHash`).
             */
            [[nodiscard]] static bool selectFiles( const PackConfig& config, const PackCooker::CookParams& params, const vector<string>& listDomain, const GamePackLists& gamePackLists, const CookJobDesc& desc,
                                                   PackSelection& outSelection )
            {
                const CookJob reachJob( CookJobDesc::make( CookerID::PackDependency, desc._settingsHash, desc._target ) );

                PackDependencyInputs inputs;
                if ( loadReachInputs( config, params, listDomain, gamePackLists, inputs ) == false )
                    return false;
                // 그래프 하나를 전체 고르기 · 기동 필수 · 씬마다의 고르기가 함께 걷는다 — 글마다 한 번 읽고 푼다.
                PackDependencySet::Graph graph( inputs._properties, DataCatalogKeyTable::makeBuilt(), config._cookRules, inputs._files, inputs._source );
                PackDependencySet        reach;
                const bool               bReached = collectReach( graph, reach );
                logSelection( inputs._listCandidates, reach );
                if ( bReached == false )
                    return false;
                PackDependencySet baseReach;
                if ( graph.hasDLC() && PackDependencySet::validateBaseGame( graph, reach, baseReach ) == false )
                    return false;
                // 출시본 대조보다 먼저 뺀다 — 그 팩이 싣지 않는 변형은 출시한 내용 목록에도 없다.
                if ( applyPlatformTexturePlan( params, inputs._uniquePlatformFile, reach, outSelection._mapSlotSuffix ) == false )
                    return false;
                outSelection._uniquePlatformFile = std::move( inputs._uniquePlatformFile );
                if ( graph.hasDLC() )
                {
                    // 본편 팩은 DLC 가 있든 없든 같아야 한다 — 본편만의 닿음을 남겨 셰이더 변형을 본편 팩과 DLC 팩으로 가른다(`PackCooker::findShaderVariantDLCs`).
                    if ( validateReleasedBase( params, listDomain, graph, reach, baseReach._uniqueIncluded ) == false )
                        return false;
                    outSelection._uniqueBaseIncluded.emplace( std::move( baseReach._uniqueIncluded ) );
                }
                const PackDiskDependencySource&            source        = inputs._source;
                const vector<PackDomainCandidates>&        listCandidate = inputs._listCandidates;
                vector<PackStagedSelection::DomainSources> listSource;
                for ( const PackDomainCandidates& candidates : listCandidate )
                {
                    PackStagedSelection::DomainSources& sources = listSource.emplace_back();
                    sources._domain                             = candidates._domain;
                    sources._listExistingID                     = candidates._listExisting;
                }
                outSelection._staged.rebuild( listSource, reach, params._mapRequestedShaderBinary );
                outSelection._uniqueIncluded           = std::move( reach._uniqueIncluded );
                outSelection._uniqueReferencedExcluded = std::move( reach._uniqueReferencedExcluded );
                outSelection._listGameLayerRoot        = inputs._files._listGameLayerRoot; // 그래프가 아래 씬 청크 고르기까지 목록을 빌려 쓴다 — 옮기지 않는다
                // 셋 다 돈다 — 한 번에 모두 알린다.
                const bool bLayersValid  = validateLayeredCatalogs( params, source, outSelection );
                const bool bSourcesValid = validateCookedSources( outSelection, listCandidate );
                const bool bAllValid     = validateCatalogKeys( params, outSelection, listCandidate ) && bLayersValid && bSourcesValid;
                if ( bAllValid == false )
                    return false;
                return planSceneChunks( config, graph, outSelection );
            }

            /** @brief 바이너리 @p binary 를 요청한 출처 묶음 가운데 에셋이 모두 @p uniqueIncluded 에 든 묶음들이 에셋을 둔 DLC 도메인(`dlc/<이름>`, 정렬)입니다. */
            static vector<string> collectOriginDLCs( const PackShaderBinary& binary, const unordered_set<string>& uniqueIncluded )
            {
                vector<string> listDLC;
                for ( const ShaderCookRequest::OriginAssets& pGroup : binary._listOrigin )
                {
                    const bool bReached = VectorUtil::allOf( *pGroup, [&uniqueIncluded]( const string& originAsset )
                    { return ContainerUtil::contains( uniqueIncluded, originAsset ); } );
                    if ( bReached == false )
                        continue;
                    for ( const string& originAsset : *pGroup )
                    {
                        const string dlcDomain = AssetPaths::findDLCDomain( originAsset );
                        if ( dlcDomain.empty() == false )
                            VectorUtil::addUnique( listDLC, dlcDomain );
                    }
                }
                VectorUtil::sort( listDLC );
                return listDLC;
            }

            /**
             * @brief `-dlc-base` 를 줬으면 굽는 DLC 가 쓰는 본편 에셋 · 본편 팩의 셰이더 변형이 출시한 본편 빌드의 내용 목록에 있는지 봅니다. 주지 않았으면 볼 것이 없다.
             * @details 기록은 디스크에서 바로 읽는다 — 팩 바이트를 정하는 입력이 아니고 쿠킹마다 다시 본다. 내용 목록이 없는 기록(`PackPatchMode::None`)은 견줄 것이 없어 오류다.
             */
            [[nodiscard]] static bool validateReleasedBase( const PackCooker::CookParams& params, const vector<string>& listDomain, PackDependencySet::Graph& graph, const PackDependencySet& reach,
                                                            const unordered_set<string>& uniqueBaseIncluded )
            {
                if ( params._releasedBaseRecordPath.empty() )
                    return true;
                const string    recordPath = params._releasedBaseRecordPath.str();
                vector<uint8>   bytes;
                PackBuildRecord record;
                if ( FileUtil::readFile( params._releasedBaseRecordPath, bytes ).has_value() == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.DLCBaseUnreadable", "팩 쿠킹: -dlc-base 의 빌드 기록 '%#' 을 읽지 못했다", recordPath );
                    return false;
                }
                if ( record.readFromBytes( bytes.data(), bytes.size(), recordPath ) == false )
                    return false; // 읽기가 까닭을 남겼다
                if ( record._patching == PackPatchMode::None )
                {
                    SW_LOG_ERROR_ID( "PackCooker.DLCBaseHasNoContentList", "팩 쿠킹: -dlc-base 의 빌드 기록 '%#' 에 내용 목록이 없다(patching none) - 본편을 -pack-build=<번호> 로 구운 기록을 준다", recordPath );
                    return false;
                }
                bool bValid = true;
                for ( const string& domain : listDomain )
                {
                    if ( isWrittenDomain( params, domain ) == false || AssetPaths::isDLCPack( domain ) == false )
                        continue;
                    const string dlcDomain = AssetPaths::findDLCDomain( domain );
                    if ( PackDependencySet::validateReleasedBaseGame( graph, reach, dlcDomain, record._listEntry ) == false )
                        bValid = false;
                    for ( const string& binaryID : PackCooker::findMissingReleasedShaderVariants( params._mapRequestedShaderBinary, reach._uniqueIncluded, uniqueBaseIncluded, dlcDomain, record._listEntry ) )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.DLCUsesUnreleasedShaderVariant", "팩 쿠킹: DLC %# 가 쓰는 본편 셰이더 변형 '%#' 이 출시한 본편 빌드 %# 의 내용 목록에 없다 - 그 변형을 실은 본편 패치를 먼저 내보낸다", dlcDomain, binaryID,
                                         record._build );
                        bValid = false;
                    }
                }
                return bValid;
            }

            /**
             * @brief 미룬 씬 @p uniqueScene 가운데 기동 필수 @p uniqueStartup 에 닿지 않은 씬마다 그 씬에서만 다시 훑은 닿음을 @p inoutListSceneReach 뒤에 더합니다(씬 id 순). 더한 씬 수는 @p outSceneCount 다.
             * @return 따라가지 못한 씬이 있으면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool appendSceneReaches( PackDependencySet::Graph& graph, const unordered_set<string>& uniqueScene, const unordered_set<string>& uniqueStartup,
                                                          vector<PackSceneChunkPlan::Dependency>& inoutListSceneReach, uint64& outSceneCount )
            {
                vector<string> listScene;
                for ( const string& sceneID : uniqueScene )
                {
                    if ( ContainerUtil::contains( uniqueStartup, sceneID ) == false )
                        listScene.push_back( sceneID );
                }
                VectorUtil::sort( listScene );
                for ( const string& sceneID : listScene )
                {
                    PackDependencySet sceneReach;
                    if ( PackDependencySet::collectFromRoots( graph, { sceneID }, sceneReach ) == false )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.SceneChunkReachFailed", "Pack cook: following references from scene '%#' failed (reasons above) - no pack is written", sceneID );
                        return false;
                    }
                    PackSceneChunkPlan::Dependency& reach = inoutListSceneReach.emplace_back();
                    reach._sceneID                        = sceneID;
                    reach._uniqueReached                  = std::move( sceneReach._uniqueIncluded );
                }
                outSceneCount = listScene.size();
                return true;
            }

            /**
             * @brief 씬 청크를 정합니다(`PackSceneChunkPlan`). 씬 패턴이 비면 할 일이 없다.
             * @details 기동 필수는 씬 패턴에 맞는 씬을 뿌리로 쓰지 않고 다시 고른 집합이다 — 게임 설정의 첫 씬처럼 다른 뿌리가 참조로 닿는 씬은 그 안에 든다.
             *          남은 씬마다 그 씬에서만 다시 훑어 닿음을 얻는다.
             *          본편 계획은 본편만의 닿음으로 세운다 — DLC 가 끼면 DLC 를 더할 때마다 내보낸 본편 청크의 경계가 옮겨진다. DLC 의 씬(같은 상대 경로의 게임 패턴에 맞는 것 —
             *          `PackDependencySet::Graph::makeRuleMatchID`)은 그 뒤에 DLC 팩의 청크로 더한다(`planDLCSceneChunks`).
             */
            [[nodiscard]] static bool planSceneChunks( const PackConfig& config, PackDependencySet::Graph& graph, PackSelection& inoutSelection )
            {
                if ( config._split._listScenePattern.empty() )
                    return true;
                unordered_set<string> uniqueDeferredRoot; // 본편의 미룬 씬
                unordered_set<string> uniqueDLCScene;     // DLC 의 미룬 씬
                for ( const string& assetID : inoutSelection._uniqueIncluded )
                {
                    if ( AssetImportRules::matchesAnyPathPattern( config._split._listScenePattern, PackDependencySet::Graph::makeRuleMatchID( assetID ) ) == false )
                        continue;
                    ( AssetPaths::findDLCDomain( assetID ).empty() ? uniqueDeferredRoot : uniqueDLCScene ).insert( assetID );
                }
                PackDependencySet startupReach;
                if ( PackDependencySet::collectBaseGame( graph, uniqueDeferredRoot, startupReach ) == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.SceneChunkEssentialFailed", "Pack cook: following references without the deferred scenes failed (reasons above) - no pack is written" );
                    return false;
                }
                uint64 sceneCount = 0;
                if ( appendSceneReaches( graph, uniqueDeferredRoot, startupReach._uniqueIncluded, inoutSelection._listSceneReach, sceneCount ) == false )
                    return false;
                expected<PackSceneChunkPlan> plan = PackSceneChunkPlan::plan( startupReach._uniqueIncluded, inoutSelection._listSceneReach );
                if ( plan.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.SceneChunkPlanInvalid", "Pack cook: scene chunks could not be planned - %#", plan.error() );
                    return false;
                }
                inoutSelection._scenePlan = std::move( *plan );
                uint64 dlcSceneCount      = 0;
                if ( graph.hasDLC() && planDLCSceneChunks( graph, uniqueDeferredRoot, uniqueDLCScene, inoutSelection._scenePlan, inoutSelection._listSceneReach, dlcSceneCount ) == false )
                    return false;
                for ( const auto& [assetID, chunk] : inoutSelection._scenePlan._mapAssetChunk )
                {
                    inoutSelection._mapStemChunk.try_emplace( PackStagedSelection::makeStemKey( assetID ), chunk );
                }
                SW_LOG_INFO_ID( "PackCooker.SceneChunkPlan", "Pack cook: %# scenes deferred to scene chunks (%# of them DLC scenes), %# assets outside the startup set (%# startup assets)", sceneCount + dlcSceneCount,
                                dlcSceneCount, static_cast<uint64>( inoutSelection._scenePlan._mapAssetChunk.size() ), static_cast<uint64>( startupReach._uniqueIncluded.size() ) );
                return true;
            }

            /**
             * @brief 본편 계획 @p inoutScenePlan 뒤에 DLC 의 씬 청크를 더하고 그 씬들의 닿음을 @p inoutListSceneReach 뒤에 더합니다. DLC 를 모두 산 플레이어의 기동 필수는 본편 · DLC 의 미룬 씬을 뿌리로 쓰지 않은 닿음이다.
             * @details DLC 가 기동 때 본편의 미룬 청크에 든 에셋을 쓰면 오류다 — 그 씬을 열지 않은 동안에는 마운트되지 않는다. DLC 의 씬이 쓰는 것은 된다(그 씬의 목록이 본편 청크를 함께 적는다).
             *          본편 에셋의 자리는 본편 계획 그대로이고 DLC 의 에셋만 새로 놓는다(`PackSceneChunkPlan::append`). 청크 팩은 DLC 도메인의 것이라 AppID 를 적고 마운트가 소유를 묻는다.
             */
            [[nodiscard]] static bool planDLCSceneChunks( PackDependencySet::Graph& graph, const unordered_set<string>& uniqueDeferredRoot, const unordered_set<string>& uniqueDLCScene, PackSceneChunkPlan& inoutScenePlan,
                                                          vector<PackSceneChunkPlan::Dependency>& inoutListSceneReach, uint64& outSceneCount )
            {
                unordered_set<string> uniqueInstalledDeferred = uniqueDeferredRoot;
                for ( const string& sceneID : uniqueDLCScene )
                {
                    uniqueInstalledDeferred.insert( sceneID );
                }
                PackDependencySet installedReach; // DLC 를 모두 산 플레이어의 기동 필수
                if ( PackDependencySet::collect( graph, uniqueInstalledDeferred, installedReach ) == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.SceneChunkEssentialFailed", "Pack cook: following references without the deferred scenes failed (reasons above) - no pack is written" );
                    return false;
                }
                bool bValid = true;
                for ( const auto& [assetID, chunk] : inoutScenePlan._mapAssetChunk )
                {
                    if ( ContainerUtil::contains( installedReach._uniqueIncluded, assetID ) == false )
                        continue;
                    SW_LOG_ERROR_ID( "PackCooker.DLCUsesDeferredChunk", "팩 쿠킹: DLC 가 기동 때 쓰는 본편 에셋 '%#' 이 씬 청크 '%#' 에 있다 - 그 씬을 열기 전에는 마운트되지 않는다. DLC 로 옮기거나 본편의 기동 필수(_listAlwaysCook)에 넣는다", assetID, chunk );
                    bValid = false;
                }
                if ( bValid == false )
                    return false;
                vector<PackSceneChunkPlan::Dependency> listDLCSceneReach;
                if ( appendSceneReaches( graph, uniqueDLCScene, installedReach._uniqueIncluded, listDLCSceneReach, outSceneCount ) == false )
                    return false;
                const expected<void> appended = inoutScenePlan.append( installedReach._uniqueIncluded, listDLCSceneReach );
                if ( appended.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.SceneChunkPlanInvalid", "Pack cook: scene chunks could not be planned - %#", appended.error() );
                    return false;
                }
                for ( PackSceneChunkPlan::Dependency& sceneReach : listDLCSceneReach )
                {
                    inoutListSceneReach.push_back( std::move( sceneReach ) );
                }
                return true;
            }

            /** @brief 항목 하나의 씬 청크입니다 — 원본은 계획의 것, 스테이징 산출물은 같은 줄기 원본의 것. 없으면 빈 글(기본 청크)입니다. */
            static string findAssignedChunk( const PackSelection& selection, const string& domain, const PackItem& item )
            {
                const string assetID = AssetPaths::makeAssetID( domain, item._relativePath );
                if ( item._source == PackItemSource::Source )
                {
                    const auto itChunk = selection._scenePlan._mapAssetChunk.find( assetID );
                    return itChunk != selection._scenePlan._mapAssetChunk.end() ? itChunk->second : string{};
                }
                if ( item._source == PackItemSource::Staged )
                {
                    const auto itChunk = selection._mapStemChunk.find( PackStagedSelection::makeStemKey( assetID ) );
                    return itChunk != selection._mapStemChunk.end() ? itChunk->second : string{};
                }
                return {};
            }

            /** @brief 디스크 파일(원본 · 스테이징) 항목입니다. 경로 해시는 팩 항목 경로에서 낸다. */
            [[nodiscard]] static PackItem makeFileItem( const string& relativePath, const AbsolutePath& absPath, PackItemSource source )
            {
                PackItem item;
                item._pathHash     = PackStreamWriter::makePathHash( relativePath );
                item._relativePath = relativePath;
                item._absPath      = absPath;
                item._contentPath  = absPath;
                item._source       = source;
                return item;
            }

            /** @brief 쿠커가 지어 담는 파일(정체성 · 머티리얼 태그 색인) 항목입니다. */
            [[nodiscard]] static PackItem makeGeneratedItem( string_view fileName, const string& text )
            {
                PackItem item;
                item._pathHash     = PackStreamWriter::makePathHash( fileName );
                item._relativePath = string( fileName );
                item._source       = PackItemSource::Generated;
                item._listGeneratedByte.assign( text.begin(), text.end() );
                return item;
            }

            /**
             * @brief 도메인 팩 작업의 설정 해시입니다 — 쿠킹 설정 해시에 그 도메인 팩이 고른 파일 목록(정렬)을 섞는다. 다른 팩의 참조가 바뀌어 고른 것이 달라지면 다시 굽는다.
             * @details 그 팩의 파일은 `AssetPaths::findUnderDomain` 이 정한다(원본이 이 도메인에 있는 산출물 포함).
             *          @p variantHash 는 DLC 팩과 나눠 싣는 셰이더 변형의 해시다(`PackDomainPlan::_variantHash`, 없으면 0 이고 섞지 않는다 — 그런 변형이 없는 쿠킹의 해시는 그대로다).
             */
            static uint64 computeSelectionHash( uint64 settingsHash, const string& domain, const PackSelection& selection, uint64 variantHash )
            {
                vector<string> listID;
                for ( const unordered_set<string>* pSet : { &selection._uniqueIncluded, &selection._uniqueReferencedExcluded } )
                {
                    for ( const string& assetID : *pSet )
                    {
                        if ( AssetPaths::findUnderDomain( assetID, domain ).empty() == false )
                            listID.push_back( assetID );
                    }
                }
                VectorUtil::sort( listID );
                // 원본 자리를 채우는 변형은 id 목록이 같아도 담는 바이트를 바꾼다.
                vector<string> listSlot;
                for ( const auto& [assetID, suffix] : selection._mapSlotSuffix )
                {
                    if ( AssetPaths::findUnderDomain( assetID, domain ).empty() == false )
                        listSlot.push_back( TextureFormatFamily::makeVariantPath( assetID, suffix ) );
                }
                VectorUtil::sort( listSlot );
                Hasher hasher;
                hasher.add( settingsHash );
                for ( const vector<string>& listRoot : selection._listGameLayerRoot ) // 층 파일은 다르게 담는다(`readSourceFile`)
                {
                    hasher.addEach( listRoot, TextCase::Exact );
                }
                hasher.addEach( listID, TextCase::Exact );
                if ( listSlot.empty() == false )
                    hasher.addEach( listSlot, TextCase::Exact );
                // 전용 파일이 생기거나 사라져도 id 목록은 같다. 데이터의 부모는 다른 도메인에도 있어 도메인으로 거르지 않는다.
                vector<string> listPlatformFile( selection._uniquePlatformFile.begin(), selection._uniquePlatformFile.end() );
                VectorUtil::sort( listPlatformFile );
                if ( listPlatformFile.empty() == false )
                    hasher.addEach( listPlatformFile, TextCase::Exact );
                if ( variantHash != 0 )
                    hasher.add( variantHash );
                return hasher.finish();
            }

            /**
             * @brief @p normalized 가 @p shaderFolder 가 아닌 백엔드의 셰이더 바이너리면 true 입니다 — 이 팩의 런타임이 읽지 않는다.
             * @details 바이너리인지와 그 형식은 바이너리 자리 규칙(`ShaderBinaryLocation::findBinaryFormat`)이 정한다.
             */
            static bool isOtherBackendShaderBinary( string_view normalized, string_view shaderFolder )
            {
                const optional<RHIBackend> format = ShaderBinaryLocation::findBinaryFormat( normalized );
                return format.has_value() && StringUtil::equals( ShaderCooker::getSubfolderForFormat( *format ), shaderFolder, TextCase::IgnoreCase ) == false;
            }

            /** @brief 폴더 성분 가운데 @p name 이 있으면 true 입니다(대소문자 무시). */
            static bool containsFolder( const vector<string_view>& listFolder, string_view name )
            {
                return ContainerUtil::containsIf( listFolder, [name]( string_view directory )
                { return StringUtil::equals( directory, name, TextCase::IgnoreCase ); } );
            }

            /**
             * @brief 굽을 도메인(`engine` · `common` · `game` · `dlc/<이름>` · `dev/<도메인>`)을 모읍니다. 팩 매니페스트가 없거나 틀렸으면 false 입니다.
             * @details 자동화 전용 팩(매니페스트 머리 `automationOnly`)은 자동화를 담는 쿠킹(`_bIncludeAutomation`)만 굽는다 — 배포 · 전용 서버 팩 폴더에 `dev/` 팩이 생기지 않는다.
             *          매니페스트가 없는 도메인을 그대로 구우면 개발 전용 폴더가 배포에 든다.
             *          언리얼이 `NeverCook` 디렉터리 · 에디터 전용 플러그인을 배포 쿠킹에서 빼는 자리다(기억에 의존).
             * @param outMapDLCAppID DLC 도메인 → 매니페스트의 `dlcAppID`. DLC 가 아닌 도메인은 없다
             */
            [[nodiscard]] static bool collectDomains( const PackCooker::CookParams& params, vector<string>& outListDomain, unordered_map<string, uint32>& outMapDLCAppID )
            {
                outListDomain.clear();
                outMapDLCAppID.clear();
                for ( const utf8* pShared : constant::path::kArrSharedPack )
                {
                    if ( FileUtil::isFolder( AssetPaths::joinContentPath( params._contentRoot, pShared ) ) )
                        outListDomain.emplace_back( pShared );
                }
                for ( string& domain : AssetPaths::collectProjectDomains( params._contentRoot ) )
                {
                    const AbsolutePath manifestPath = AssetPaths::findPlatformContentPath( params._contentRoot, params._platformID, ContentPackManifest::makeAssetID( domain ) );
                    string             text;
                    const ReadResult   read = FileUtil::readOptionalTextFile( manifestPath, text );
                    if ( read != ReadResult::Read )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.PackManifestUnreadable", "Pack cook: the pack manifest %# is missing or could not be read", manifestPath.str() );
                        return false;
                    }
                    const expected<ContentPackManifest> manifest = ContentPackManifest::parseText( text, manifestPath.str() );
                    if ( manifest.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.PackManifestInvalid", "Pack cook: %# - %#", manifestPath.str(), manifest.error() );
                        return false;
                    }
                    const expected<void> valid = manifest->validateForPack( domain ); // 팩 목록에 닿지 않는 팩도 여기서 본다 — AppID 없는 DLC 팩은 누구에게나 붙는다
                    if ( valid.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.PackManifestInvalid", "Pack cook: %# - %#", manifestPath.str(), valid.error() );
                        return false;
                    }
                    if ( manifest->isAutomationOnly() && params._bIncludeAutomation == false )
                    {
                        SW_LOG_INFO_ID( "PackCooker.AutomationPackSkipped", "Pack cook: %# is for automation and the editor only - this cook has no automation runner, so it is not cooked", domain );
                        continue;
                    }
                    if ( manifest->getDLCAppID() != 0 )
                        outMapDLCAppID.emplace( domain, manifest->getDLCAppID() );
                    outListDomain.push_back( std::move( domain ) );
                }
                return true;
            }

            /** @brief 게임 프리셋(`Config/Game/<게임>.json`)을 파일 이름 차례로 읽어 @p outListGameConfig 에 채웁니다. 폴더를 나열하지 못하거나 프리셋을 읽지 못하면 오류입니다. */
            [[nodiscard]] static bool readGameConfigs( const PackCooker::CookParams& params, vector<GameConfig>& outListGameConfig )
            {
                outListGameConfig.clear();
                const AbsolutePath   folder = params._projectRoot.join( sw::config::kDirRuntimeGamePreset );
                vector<AbsolutePath> listConfigPath;
                if ( FileUtil::collectFiles( folder, ".json", listConfigPath, ScanDepth::TopOnly ) == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.GameConfigFolderUnreadable", "Pack cook: the game preset folder %# could not be listed - game cook rules cannot be merged", folder.str() );
                    return false;
                }
                VectorUtil::sort( listConfigPath );
                for ( const AbsolutePath& configPath : listConfigPath )
                {
                    GameConfig& gameConfig = outListGameConfig.emplace_back();
                    if ( ConfigReader::readConfigFile( gameConfig, configPath ) != ReadResult::Read )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.GameConfigUnreadable", "Pack cook: the game preset %# could not be read (reasons above)", configPath.str() );
                        return false;
                    }
                }
                return true;
            }

            /**
             * @brief 굽는 게임 팩마다 그 게임 프리셋(`Config/Game/<게임>.json`)의 쿠킹 규칙(`GameConfig::_cookRules`)을 @p inoutRules 뒤에 합칩니다(`PackCookRules::mergeGameRules`).
             * @details 굽지 않는 게임의 규칙은 합치지 않는다. 게임 규칙은 그 게임 몫의 팩(게임 팩 + 의존 팩, 공용 팩 밖 — `PackCookRules::collectGameOwnedPackRoots`)에 묶여
             *          다른 게임 팩에 새지 않는다. 프리셋 · 팩 목록을 읽지 못하면 오류입니다.
             *          파일 이름 순으로 합친다(결과가 디렉터리 순서에 기대지 않게). 합친 규칙은 설정 해시에 들어가 게임 규칙이 바뀌면 다시 굽는다.
             *          읽은 팩 목록은 @p outGamePackLists 에 남겨 고르기가 다시 읽지 않는다.
             */
            [[nodiscard]] static bool mergeGameCookRules( const PackCooker::CookParams& params, const vector<string>& listDomain, PackCookRules& inoutRules, GamePackLists& outGamePackLists )
            {
                outGamePackLists.clear();
                vector<GameConfig> listGameConfig;
                if ( readGameConfigs( params, listGameConfig ) == false )
                    return false;
                for ( const GameConfig& gameConfig : listGameConfig )
                {
                    const PathKey packRoot = PathUtil::normalizePath( gameConfig._packRoot.get() );
                    const bool    bCooked  = ContainerUtil::containsIf( listDomain, [&packRoot]( const string& domain )
                    { return PathUtil::normalizePath( domain ) == packRoot; } );
                    if ( bCooked == false )
                        continue;
                    expected<ContentPackList> packs = ContentPackList::load( packRoot.str() );
                    if ( packs.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.GamePackListUnreadable", "Pack cook: the packs of game '%#' could not be listed - %#", packRoot.str(), packs.error() );
                        return false;
                    }
                    if ( inoutRules.mergeGameRules( PackCookRules::collectGameOwnedPackRoots( *packs ), gameConfig._cookRules ) == false )
                        return false;
                    outGamePackLists.insert_or_assign( packRoot.str(), std::move( *packs ) );
                }
                return true;
            }

            /** @brief 팩 쿠킹 한 번의 준비물입니다: 굽는 도메인, 엔진 규칙에 굽는 게임들의 규칙을 합친 설정 사본, 게임마다 읽은 팩 목록. */
            struct PackCookPlan
            {
                vector<string>                _listDomain;
                unordered_map<string, uint32> _mapDLCAppID; ///< DLC 도메인 → 스토어 AppID
                PackConfig                    _config;
                GamePackLists                 _gamePackLists;
            };

            /** @brief 이 쿠킹이 도메인 @p domain 의 팩을 쓰면 true 입니다 — `_onlyDLC` 가 있으면 그 DLC 의 것(개발 전용 팩 포함)만 쓴다. */
            static bool isWrittenDomain( const PackCooker::CookParams& params, string_view domain )
            {
                const string dlcDomain = AssetPaths::findDLCDomain( domain );
                return params._onlyDLC.empty() || StringUtil::equals( PathUtil::getFileNamePart( dlcDomain ), params._onlyDLC, TextCase::IgnoreCase );
            }

            /**
             * @brief 도메인을 모으고(비면 오류) 설정 사본에 게임 규칙을 합칩니다. 셰이더 굽기 앞의 리치(`collectReachedAssets`)와 팩 쿠킹(`cookAllPacks`)이 같은 준비를 쓴다 —
             *        고르는 것이 갈리면 굽지 않은 변형을 팩이 찾는다. 게임 규칙은 @p gameRulesDesc 작업 범위 안에서 읽는다.
             */
            [[nodiscard]] static bool prepareCook( const PackConfig& engineConfig, const PackCooker::CookParams& params, const CookJobDesc& gameRulesDesc, PackCookPlan& outPlan )
            {
                if ( collectDomains( params, outPlan._listDomain, outPlan._mapDLCAppID ) == false )
                    return false;
                const bool bWritesAny = ContainerUtil::containsIf( outPlan._listDomain, [&params]( const string& domain )
                { return isWrittenDomain( params, domain ); } );
                if ( params._onlyDLC.empty() == false && bWritesAny == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.CookDLCUnknown", "팩 쿠킹: -cook-dlc=%# 인 DLC 가 없다(%# 아래의 dlc/<이름>)", params._onlyDLC, params._contentRoot.str() );
                    return false;
                }
                if ( params._releasedBaseRecordPath.empty() == false && params._onlyDLC.empty() )
                {
                    SW_LOG_ERROR_ID( "PackCooker.DLCBaseNeedsCookDLC", "팩 쿠킹: -dlc-base 는 -cook-dlc=<이름> 과 함께만 준다 - 출시한 본편과 견줄 DLC 를 모른다" );
                    return false;
                }
                if ( outPlan._listDomain.empty() )
                {
                    SW_LOG_ERROR_ID( "PackCooker.PackCookFoundNo", "Pack cook found no domain folder under %#", params._contentRoot.str() );
                    return false;
                }
                // 엔진 규칙 뒤에 굽는 게임들의 규칙을 합친 사본이 이 쿠킹의 설정이다(언리얼 DefaultGame.ini 의 쿠킹 설정이 엔진 기본을 덮는 자리).
                outPlan._config = engineConfig;
                const CookJob gameRulesJob{ gameRulesDesc };
                return mergeGameCookRules( params, outPlan._listDomain, outPlan._config._cookRules, outPlan._gamePackLists );
            }

            /** @brief 그래프의 뿌리부터 참조를 따라 담을 것을 모읍니다. 실패하면 오류를 남기고 false 입니다(까닭은 그래프가 먼저 남겼다). */
            [[nodiscard]] static bool collectReach( PackDependencySet::Graph& graph, PackDependencySet& outReach ) // 그래프는 걷는 동안 읽은 글을 캐시한다
            {
                if ( PackDependencySet::collect( graph, {}, outReach ) )
                    return true;
                SW_LOG_ERROR_ID( "PackCooker.PackDependencyFailed", "Pack cook: following references from the cook roots failed (reasons above) - no pack is written" );
                return false;
            }

            /** @brief 작업 키의 설정 해시입니다 — 담는 규칙과 팩 바이트를 정하는 값 모두(설정 전체 · 셰이더 폴더 · 빌드 타깃). 설정을 글로 못 쓰면 오류입니다. */
            [[nodiscard]] static expected<uint64> computeSettingsHash( const PackConfig& config, const PackCooker::CookParams& params )
            {
                expected<string> configText = JSONSerializer::serialize( &config, *PackConfig::StaticType() );
                if ( configText.has_value() == false )
                    return unexpected( configText.error() );
                string canonical = std::move( *configText );
                for ( const AssetImportedFolder& imported : engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>().getIdentityRules()._listImportedFolder )
                {
                    canonical.append( "\nimported=" ).append( imported._folder ).append( imported._bPackedSource ? ";packed" : ";raw" );
                    for ( const string& suffix : imported._listOutputSuffix )
                    {
                        canonical.append( ";" ).append( suffix ); // 팩 포함 폴더는 산출물 접미사도 담는다(`AssetImportedFolder::isExcludedFromPack`)
                    }
                }
                for ( const string& extension : params._listStoredExtension )
                {
                    canonical.append( "\nstored=" ).append( extension );
                }
                for ( const string& domain : params._listSearchPriority ) // 팩 헤더의 마운트 우선순위가 이 차례다
                {
                    canonical.append( "\nsearch=" ).append( domain );
                }
                canonical.append( "\nshader=" ).append( params._shaderFolder ).append( "\ntarget=" ).append( BuildTargetInfo::getName( params._buildTarget ) );
                for ( const utf8* const* ppRoot = config::kArrXMLCatalogRoot; *ppRoot != nullptr; ++ppRoot ) // 이진으로 담을 루트는 코드 선언이 정한다 - 선언만 더한 카탈로그가 글로 담긴 채 재사용되지 않게
                {
                    canonical.append( "\nroot=" ).append( *ppRoot );
                }
                // 팩 형식 버전도 설정이다 - 형식을 올리면 옛 형식의 산출물을 재사용하지 않는다(리더가 거절할 팩을 남기지 않게).
                // 상속 합치기 규칙 표도 그렇다 - 선언에서 만든 표는 게임 형식의 선언을 고치면 바뀌는데 쿠커의 코드 입력(`CookCodeInputs.json`)은 그 선언을 보지 않는다.
                fixed_string<constant::buffer::kMax64> formatLine;
                formatstring( formatLine, "\nformat=%#\nrules=%#", kPackFormat._version, DataInheritanceSchema::getDeclaredDigest() );
                canonical.append( formatLine.c_str() );
                return Hash::compute( canonical.c_str(), canonical.size(), TextCase::Exact );
            }

            /**
             * @brief 파일 하나를 읽어 팩에 담습니다. 디스크 읽기 입구(`AssetIO::readBinaryFile`)가 읽기와 작업 입력 기록(`CookJob::recordDiskReadInput`)을 함께 한다.
             * @details 팩은 마운트된 팩이 아니라 느슨한 트리 · 스테이징(콘텐츠 루트 밖)에서 베이크하므로 디스크 경로로 읽는다.
             *          읽기 시간에는 입력 해시가 들어 있다.
             */
            [[nodiscard]] static bool readStagedFile( const AbsolutePath& absPath, PackCookTiming& inoutTiming, vector<uint8>& outBytes )
            {
                const Stopwatch readWatch;
                const bool      bRead = AssetIO::readBinaryFile( absPath, outBytes );
                inoutTiming._readNanos += readWatch.getElapsed().toNanoseconds();
                if ( bRead == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.PackCookCouldNot", "Pack cook: could not read '%#'", absPath.str() );
                    return false;
                }
                return true;
            }

            /**
             * @brief 소스 파일 하나를 팩에 담습니다. 부모를 가리키는 데이터(`_base`)는 펼친 한 벌을 담습니다 — 런타임은 펼친 결과만 읽어 비용이 없다(`DataInheritance`).
             * @details 부모도 디스크 입구로 읽으므로 이 작업의 입력이 되어, 부모가 바뀌면 팩을 다시 굽는다. 스스로 쿠킹본을 만드는 종류(프리팹 변형 — `PrefabCooker::cookAll`)는 그 쿠커가 펼쳤다.
             *          펼치지 못하면 쿠킹 실패다 — 부모 없이 자식 칸만 담지 않는다. 카탈로그 참조 규칙(@p references)이 있는 루트는 펼친 글로 참조를 보고, 필수 참조가 깨졌으면
             *          쿠킹 실패다 — 런타임 카탈로그 읽기와 같은 표 · 같은 검사라 실행해야 드러나던 깨진 id 가 팩에 담기지 않는다.
             *          덮어쓰기 층(@p bLayer)은 읽을 때 원본 위에 얹히는 차이라 쿠킹 축 조건만 풀어 글로 담는다 — 부모 · 참조는 원본과 합쳐야 답할 수 있다(`validateLayeredCatalogs`).
             */
            [[nodiscard]] static bool readSourceFile( string_view relativePath, const AbsolutePath& absPath, const PackCooker::CookParams& params, const DataCatalogReferenceRules& references,
                                                      bool bLayer, PackCookTiming& inoutTiming, vector<uint8>& outBytes )
            {
                vector<uint8>& bytes = outBytes;
                if ( readStagedFile( absPath, inoutTiming, bytes ) == false )
                    return false;
                const string_view text = StringUtil::viewBytes( bytes );
                if ( CookSourceRules::isCookableSource( relativePath ) )
                    return true;
                if ( bLayer )
                {
                    string layerText{ text };
                    if ( resolveCookConditions( layerText, absPath.str() ) == false )
                        return false;
                    bytes.assign( layerText.begin(), layerText.end() );
                    return true;
                }
                DataInheritanceDiskSource source{ params._contentRoot, params._platformID, engine::EngineScopeUtil::getSubsystem<AssetIOPolicy>().findInheritanceMaxDepth() };
                string                    flatText;
                bool                      bComposed = false;
                if ( AssetComposer::forPackCook( source ).compose( text, absPath.str(), flatText, bComposed ) == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.PackCookCouldNotFlatten", "Pack cook: could not flatten '%#'", absPath.str() );
                    return false;
                }
                const string_view packedText = bComposed ? string_view{ flatText } : text;
                if ( DataCatalogTextFilter::isRootMentioned( references, packedText ) )
                {
                    XMLDocument doc;
                    const bool  bBrokenReference = doc.parse( packedText, absPath.str() ) && validateReferences( references, doc.getRoot(), absPath.str() ) == false;
                    if ( bBrokenReference )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.PackCookBrokenReference", "Pack cook: '%#' names ids that are not in the file (rules in %#)", absPath.str(), DataCatalogReferenceRules::kTableAssetID );
                        return false;
                    }
                }
                // 카탈로그는 이진 쿠킹본으로 담는다(`XMLBinary`). 로드 축 조건이 남은 글은 읽을 때 풀어야 하므로 글로 둔다.
                if ( DataCatalogTextFilter::isCookedRootMentioned( references, packedText ) )
                {
                    XMLDocument doc;
                    const bool  bParsed  = doc.parse( packedText, absPath.str() );
                    const bool  bCatalog = bParsed && references.isCookedRoot( doc.getRoot().getName() ) && hasCondition( doc.getRoot() ) == false;
                    if ( bCatalog )
                    {
                        vector<uint8> cookedBytes;
                        if ( XMLBinary::encode( doc.getRoot(), cookedBytes ) )
                        {
                            bytes = std::move( cookedBytes );
                            return true;
                        }
                    }
                    // 읽지 못한 카탈로그를 글로 담지 않는다 — 배포본에서야 드러난다. 루트가 다른 글(이름이 글 속에 나왔을 뿐이다)은 그대로 담는다.
                    const bool bCatalogNotCooked = bParsed == false || bCatalog;
                    if ( XMLDocument::isDocumentPath( relativePath ) && bCatalogNotCooked )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.CatalogNotCooked", "Pack cook: catalog '%#' could not be cooked to binary (%#)", absPath.str(), doc.getLastError() );
                        return false;
                    }
                }
                if ( bComposed )
                    bytes.assign( flatText.begin(), flatText.end() );
                return true;
            }

            /**
             * @brief 항목 @p item 이 키를 고르는 셰이더 리플렉션 매니페스트면(`PackItem::_listManifestKey`) 읽은 바이트 @p inoutBytes 를 고른 매니페스트로 바꿉니다. 아니면 그대로 둔다.
             * @details 스테이징의 매니페스트는 그대로 읽어 작업의 입력으로 남기고(바뀌면 다시 굽는다) 담는 바이트만 바꾼다. 형식이 틀린 매니페스트는 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool filterReflectionManifest( const PackItem& item, vector<uint8>& inoutBytes )
            {
                if ( item._listManifestKey.empty() )
                    return true;
                vector<uint8> filtered;
                if ( ShaderReflectionLibrary::filterManifest( inoutBytes, item._listManifestKey, item._manifestFilter, item._absPath.str(), filtered ) == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.ReflectionManifestUnreadable", "팩 쿠킹: 셰이더 리플렉션 매니페스트 '%#' 을 읽지 못해 DLC 몫의 변형을 가르지 못했다 - 셰이더를 다시 굽는다", item._absPath.str() );
                    return false;
                }
                inoutBytes = std::move( filtered );
                return true;
            }

            /**
             * @brief 모은 항목을 경로 해시 순으로 세워 하나씩 읽고 @p outputPath 에 스트림으로 씁니다. 항목은 하나씩(창 크기까지)만 들고 내용 해시를 함께 센다.
             * @return 같은 경로가 두 번이거나 읽기 · 쓰기가 실패하면 이유를 오류로 남기고 false 입니다.
             */
            [[nodiscard]] static bool writePackItems( const PackWriterDesc& writerDesc, const AbsolutePath& outputPath, const PackCooker::CookParams& params, const PackSelection& selection,
                                                      const DataCatalogReferenceRules& references, vector<PackItem>& inoutListItem, PackCookTiming& inoutTiming, PackStreamWriter::WriteResult& outResult )
            {
                VectorUtil::sort( inoutListItem, []( const PackItem& left, const PackItem& right )
                { return left._pathHash < right._pathHash; } );
                PackStreamWriter writer;
                expected<void>   step = writer.open( outputPath, writerDesc );
                for ( size_t index = 0; index < inoutListItem.size() && step.has_value(); ++index )
                {
                    PackItem&     item = inoutListItem[index];
                    vector<uint8> bytes;
                    bool          bRead = true;
                    if ( item._source == PackItemSource::Source )
                        bRead = readSourceFile( item._relativePath, item._contentPath, params, references, isLayerFile( selection, AssetPaths::makeAssetID( writerDesc._mountDomain, item._relativePath ) ), inoutTiming, bytes );
                    else if ( item._source == PackItemSource::Staged )
                        bRead = readStagedFile( item._contentPath, inoutTiming, bytes ) && filterReflectionManifest( item, bytes );
                    else
                        bytes = std::move( item._listGeneratedByte );
                    if ( bRead == false )
                        return false; // 읽기가 이유를 남겼다. 소멸하는 쓰기가 임시 파일을 지운다
                    const expected<PackEntryStorage> storage = PackEntryStorageRule::select( item._relativePath, params._listStoredExtension );
                    if ( storage.has_value() == false )
                        return false; // 규칙이 이유를 남겼다. 소멸하는 쓰기가 임시 파일을 지운다
                    step = writer.append( item._relativePath, *storage, std::move( bytes ) );
                }
                expected<PackStreamWriter::WriteResult> closed = step.has_value() ? writer.close() : expected<PackStreamWriter::WriteResult>( unexpected( step.error() ) );
                if ( closed.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.PackWriteFailed", "Pack cook: could not write %# - %#", outputPath.str(), closed.error() );
                    return false;
                }
                outResult = *closed;
                return true;
            }

            /**
             * @brief 팩에 담은 소스 파일 하나의 정체성(GUID)을 팩 색인(@p inoutIndex)에 한 줄 더합니다 — 배포본에는 `.meta` 가 없어(PackConfig 가 뺀다) 정체성은 이 색인이 나른다.
             * @details 정체성을 건너뛰는 파일(`AssetIdentityRules::classify`)은 줄이 없다 — 경로로 가리킨다.
             *          그 밖에 정체성이 없는 파일(원본을 잃은 산출물 포함)은 쿠킹 실패다 — 경로로 대신하지 않는다(`py -3 -m Scripts asset-ids --fix`).
             *          정체성은 디스크 입구(`AssetIO::readTextFile`)로 읽는다. 그래야 이 작업의 입력이 되어 GUID 가 바뀌면 팩을 다시 굽는다.
             */
            [[nodiscard]] static bool addPackedIdentity( const AssetIdentityRules& rules, const string& domain, const PackItem& item, AssetPackIndex& inoutIndex )
            {
                const string            assetID = AssetPaths::makeAssetID( domain, item._relativePath );
                const AssetIdentityType type    = rules.classify( assetID );
                if ( type == AssetIdentityType::Skipped || type == AssetIdentityType::Sidecar )
                    return true;
                const optional<AssetGUID> guid = rules.readIdentity( item._absPath, assetID, &AssetIO::readTextFile );
                if ( guid.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.PackCookNoIdentity", "Pack cook: '%#' has no asset GUID - run py -3 -m Scripts asset-ids --fix", assetID );
                    return false;
                }
                inoutIndex._listEntry.push_back( AssetIndexEntry{ *guid, assetID } );
                return true;
            }

            /**
             * @brief 도메인에 담는 머티리얼마다 태그 줄(셰이더 경로 · define)을 만든 색인 글입니다. 셰이더가 없는 구성(전용 서버)은 빈 색인이다(그리지 않는다).
             * @details 줄은 런타임 소스 실행과 같은 함수로 만든다(`MaterialTagIndex::makeEntry` — 머티리얼을 읽은 define). 열쇠는 팩 색인과 같은 규칙의 참조 글이다
             *          (`AssetIdentityRules::makeIdentityReference` — GUID, 원본 없는 산출물은 경로). 정체성이 없는데 산출물도 아니거나 읽지 못한 머티리얼은 건너뛰지 않고 오류다.
             */
            [[nodiscard]] static expected<string> makeMaterialTagIndexText( const AssetIdentityRules& rules, const string& domain, const PackCooker::CookParams& params, const vector<PackItem>& listItem )
            {
                MaterialTagIndex index;
                for ( const PackItem& item : listItem )
                {
                    const bool bSourceMaterial = item._source == PackItemSource::Source && StringUtil::endsWith( item._relativePath, Material::kExtension, TextCase::IgnoreCase );
                    if ( params._shaderFolder.empty() || bSourceMaterial == false )
                        continue;
                    const string     assetID   = AssetPaths::makeAssetID( domain, item._relativePath );
                    expected<string> reference = rules.makeIdentityReference( assetID, rules.readIdentity( item._absPath, assetID, &AssetIO::readTextFile ) );
                    if ( reference.has_value() == false )
                        return unexpected( reference.error() );
                    const shared_ptr<Material> material = Material::create();
                    if ( material->loadFromFile( item._contentPath ) == false )
                        return unexpected( Error{ Error::Type::InvalidArgument, "a packed material could not be read", assetID } );
                    index._listEntry.push_back( MaterialTagIndex::makeEntry( std::move( *reference ), *material ) );
                }
                return index.makeText();
            }

            /** @brief 도메인 리다이렉트 표의 정체성 대체 줄을 팩 색인에 더합니다. 읽지 못했거나 틀렸으면 이유가 남고 false 입니다. */
            [[nodiscard]] static bool addIdentityRedirects( const PackItem& item, AssetPackIndex& inoutIndex )
            {
                string text;
                if ( AssetIO::readTextFile( item._contentPath, text ) == false )
                    return false;
                const expected<vector<AssetIdentityRedirect>> listRow = AssetRedirect::parseIdentityRows( text, item._contentPath.str() );
                if ( listRow.has_value() == false )
                    return false;
                inoutIndex._listRedirect.insert( inoutIndex._listRedirect.end(), listRow->begin(), listRow->end() );
                return true;
            }

            /**
             * @brief 팩 쿠킹 요약 한 줄을 남깁니다 — 단계별 ms 로 병렬 압축의 효과를 잰다.
             * @details `compress` 는 `벽시계 / CPU 합` 이다(CPU 합이 직렬로 돌았다면 든 시간이라 둘의 비가 병렬 효과). `hash` 는 입력 내용 해시(`readSourceFile` · `readStagedFile`)와 출력 내용 해시(`CookCache` 의 재사용 판정 · 기록)에 쓴 시간이고,
             *          바뀐 것 없는 실행에서는 출력 해시가 거의 전부다. `other` 는 총 시간에서 나머지 단계를 뺀 몫이다 — 출력 읽기 · DDC 저장 · 기록 쓰기 · 폴더 훑기.
             */
            static void logSummary( uint32 packCount, uint32 failedCount, string_view target, int64 totalNanos, int64 hashNanos, const PackCookTiming& timing )
            {
                const PackWriteStats& write      = timing._write;
                const int64           otherNanos = totalNanos - ( timing._readNanos + write._compressWallNanos + write._layoutNanos + hashNanos + write._writeNanos );
                SW_LOG_INFO_ID( "PackCooker.PackCookPacksWritten", "Pack cook: %# packs written or reused, %# failed (target %#) in %# ms - read %# ms, compress %# ms wall / %# ms cpu, layout %# ms, hash %# ms, write %# ms, other %# ms (%# files, %# bytes)",
                                packCount, failedCount, target, totalNanos / constant::time::kNanosecondsPerMillisecond, timing._readNanos / constant::time::kNanosecondsPerMillisecond,
                                write._compressWallNanos / constant::time::kNanosecondsPerMillisecond, write._compressCPUNanos / constant::time::kNanosecondsPerMillisecond,
                                write._layoutNanos / constant::time::kNanosecondsPerMillisecond, hashNanos / constant::time::kNanosecondsPerMillisecond,
                                write._writeNanos / constant::time::kNanosecondsPerMillisecond, otherNanos / constant::time::kNanosecondsPerMillisecond, write._entryCount, write._inputBytes );
            }

            /** @brief 본편 도메인의 스테이징 셰이더 바이너리 가운데 DLC 팩이 싣는 변형 하나입니다(`PackCooker::findShaderVariantDLCs`). */
            struct DLCShaderVariant
            {
                string         _relativePath; ///< 본편 도메인 기준 경로(`shaders/bin/dx12/<파일>`)
                AbsolutePath   _absPath;
                vector<string> _listDLC; ///< 싣는 DLC 도메인(`dlc/<이름>`, 정렬)
            };

            /** @brief 도메인 하나에서 담을 항목의 목록과 알릴 것(낡은 잔재 · 뺀 셰이더 바이너리)입니다. 파일은 읽지 않는다(목록만). */
            struct DomainListing
            {
                vector<DLCShaderVariant> _listDLCVariant; ///< 이 도메인(본편)의 팩 대신 DLC 팩이 싣는 셰이더 변형 — `assignDLCShaderVariants` 가 그 DLC 의 목록으로 옮긴다
                vector<PackItem>         _listItem;
                vector<PackItem>         _listReferencedExcluded; ///< 닿았지만 싣지 않는 원본 — 정체성 색인에만 줄이 든다
                vector<string>           _listStale;
                DroppedShaderList        _droppedRequested; ///< 닿은 출처가 요청했는데 원본이 닿지 않아 뺀 것 — 런타임이 찾을 셰이더가 팩에 없다(경고)
                DroppedShaderList        _droppedOther;     ///< 닿지 않은 출처만 요청했거나 요청 밖(낡은 잔재 등) — 정보 줄
                DroppedShaderList        _strippedVariant;  ///< 원본은 닿았지만 요청한 출처가 하나도 닿지 않은 변형(`PackCooker::isStrippedShaderVariant`) — 정보 줄
            };

            /**
             * @brief 도메인의 원본 · 스테이징 목록에서 담을 항목을 고릅니다(정체성 색인 항목은 넣지 않는다 — 첫 팩의 작업이 만든다). 나누기와 팩 작업이 같은 함수를 써 같은 목록을 본다.
             * @details 목록은 `CookJob::collectFiles` 로 읽어 작업 안이면 그 작업의 입력이 된다(파일이 생기거나 사라지면 다시 굽는다).
             */
            [[nodiscard]] static bool collectDomainItems( const PackConfig& config, const PackCooker::CookParams& params, const string& domain, const PackSelection& selection, DomainListing& outListing )
            {
                const AbsolutePath stagedDir = params._cookedDir.join( domain );

                vector<PackSourceFile> listSource;
                if ( collectDomainSources( params, domain, listSource ) == false )
                    return false;
                for ( const PackSourceFile& source : listSource )
                {
                    if ( ContainerUtil::contains( selection._uniqueReferencedExcluded, source._assetID ) )
                        outListing._listReferencedExcluded.push_back( makeFileItem( source._pathInPack, source._absPath, PackItemSource::Source ) );
                    if ( PackCooker::shouldIncludeFile( source._domainPath, PackItemSource::Source, config, params._shaderFolder, params._buildTarget ) == false )
                        continue;
                    // 산출물은 스테이징에만 있다. 소스 트리에 남은 것은 낡은 쿠킹 잔재이고, Dev 런타임이 소스가 없을 때 그것으로 물러나 실패를 가리므로 넣지 않는다.
                    if ( CookSourceRules::isCookedOutput( source._domainPath ) )
                    {
                        outListing._listStale.push_back( source._pathInPack );
                        continue;
                    }
                    if ( ContainerUtil::contains( selection._uniqueIncluded, source._assetID ) == false )
                        continue; // 뿌리에서 참조로 닿지 않는다 - 이 빌드의 게임이 쓰지 않는다(`PackDependencySet`)
                    PackItem item       = makeFileItem( source._pathInPack, source._absPath, PackItemSource::Source );
                    item._contentPath   = source._contentPath;
                    const auto slotIter = selection._mapSlotSuffix.find( source._assetID );
                    if ( slotIter != selection._mapSlotSuffix.end() )
                        item._contentPath = source._absPath.removeExtension().appendSuffix( TextureFormatFamily::makeVariantPath( ".dds", slotIter->second ) );
                    outListing._listItem.push_back( std::move( item ) );
                }

                vector<AbsolutePath> listStagedFile;
                if ( CookJob::collectFiles( stagedDir, "", listStagedFile ) == false )
                    return false;
                for ( const AbsolutePath& absPath : listStagedFile )
                {
                    string relativePath;
                    if ( tryMakeListedRelativePath( stagedDir.str(), absPath.str(), relativePath ) == false )
                        return false;
                    if ( PackCooker::shouldIncludeFile( relativePath, PackItemSource::Staged, config, params._shaderFolder, params._buildTarget ) == false )
                        continue;
                    // 산출물은 그 원본(같은 줄기의 원본 · 셰이더 원본)이 쓰일 때만 담는다 - 쓰지 않는 씬의 쿠킹본 · 쓰지 않는 셰이더의 바이너리를 싣지 않는다.
                    const string assetID = AssetPaths::makeAssetID( domain, relativePath );
                    if ( selection._staged.isSelected( domain, relativePath ) == false )
                    {
                        if ( ShaderBinaryLocation::findBinaryFormat( assetID ).has_value() )
                        {
                            ( PackCooker::isRequestedByReachedOrigin( params._mapRequestedShaderBinary, selection._uniqueIncluded, assetID ) ? outListing._droppedRequested : outListing._droppedOther )
                                .add( relativePath );
                        }
                        continue;
                    }
                    // 원본 셰이더가 닿아도 그 변형을 낸 파이프라인 · 머티리얼이 팩에 없으면 싣지 않는다(유니티 variant stripping 자리).
                    if ( PackCooker::isStrippedShaderVariant( params._mapRequestedShaderBinary, selection._uniqueIncluded, assetID ) )
                    {
                        outListing._strippedVariant.add( relativePath );
                        continue;
                    }
                    // 본편 도메인 셰이더의 변형을 DLC 만 요청했으면 그 DLC 팩이 싣는다 — 본편 팩은 DLC 가 있든 없든 같다. DLC 제 도메인의 셰이더는 제 팩에 그대로 담긴다.
                    const bool bBaseDomainWithDLC = selection._uniqueBaseIncluded.has_value() && AssetPaths::findDLCDomain( domain ).empty();
                    if ( bBaseDomainWithDLC )
                    {
                        vector<string> listDLC = PackCooker::findShaderVariantDLCs( params._mapRequestedShaderBinary, selection._uniqueIncluded, *selection._uniqueBaseIncluded, assetID );
                        if ( listDLC.empty() == false )
                        {
                            outListing._listDLCVariant.push_back( DLCShaderVariant{ relativePath, absPath, std::move( listDLC ) } );
                            continue;
                        }
                    }
                    outListing._listItem.push_back( makeFileItem( relativePath, absPath, PackItemSource::Staged ) );
                }
                return true;
            }

            /** @brief 목록을 고르며 본 것(낡은 잔재 · 뺀 셰이더 바이너리)을 한 번 알립니다 — 나누기 단계가 부른다(팩 몫마다 되풀이하지 않는다). */
            static void logListingNotes( const PackCooker::CookParams& params, const string& domain, const DomainListing& listing )
            {
                if ( listing._listStale.empty() == false )
                {
                    SW_LOG_WARNING_ID( "PackCooker.PackCookStaleCooked", "Pack cook: %# has %# stale cooked files in the source tree (first: %#) - delete them; they are not packed", domain,
                                       listing._listStale.size(), listing._listStale.front() );
                }
                if ( listing._droppedRequested._count > 0 )
                {
                    SW_LOG_WARNING_ID( "PackCooker.PackCookDroppedRequestedShader",
                                       "Pack cook: %# drops %# requested %# shader binaries whose source shader is not reached from the cook roots - the runtime will not find them (first: %#)",
                                       domain, listing._droppedRequested._count, params._shaderFolder, listing._droppedRequested._names );
                }
                if ( listing._droppedOther._count > 0 )
                {
                    SW_LOG_INFO_ID( "PackCooker.PackCookDroppedShaderBinaries", "Pack cook: %# drops %# %# shader binaries outside the cook requests (first: %#)", domain,
                                    listing._droppedOther._count, params._shaderFolder, listing._droppedOther._names );
                }
                if ( listing._strippedVariant._count > 0 )
                {
                    SW_LOG_INFO_ID( "PackCooker.PackCookStrippedShaderVariants", "Pack cook: %# strips %# %# shader variants whose pipeline or material is not in the pack (first: %#)", domain,
                                    listing._strippedVariant._count, params._shaderFolder, listing._strippedVariant._names );
                }
            }

            /**
             * @brief 팩 몫 작업의 설정 해시입니다 — 도메인의 고르기 해시에 청크 · 번호 · 담을 경로 해시를 섞는다(경계가 옮겨지면 다시 굽는다).
             * @details 블록 해시 표를 쓰는 몫(미루는 청크 — @p pBlockDigestProvider 가 있다)은 표식을 더 섞는다. 표 없이 구운 지난 기록 · DDC 의 팩을 되살리면
             *          서명 채널이 그 청크를 열지 못한다. 기동 필수 몫의 해시는 그대로라 다시 굽지 않는다.
             */
            static uint64 computePartHash( uint64 selectionHash, const PackCooker::Part& part, const INetSecurityProvider* pBlockDigestProvider, uint64 manifestHash, uint32 dlcAppID )
            {
                constexpr uint64 kBlockHashTableSalt = 0x53574B4248415348ull; // "SWKBHASH" — 값은 뜻이 없고 표가 있는 몫을 가르기만 한다
                Hasher           hasher;
                hasher.add( selectionHash ).add( part._chunk, TextCase::Exact ).add( part._number );
                for ( const uint64 pathHash : part._listPathHash )
                {
                    hasher.add( pathHash );
                }
                if ( pBlockDigestProvider != nullptr )
                    hasher.add( kBlockHashTableSalt );
                if ( manifestHash != 0 ) // 청크 목록을 담는 첫 팩(`tryMakeManifestItems`)
                    hasher.add( manifestHash );
                if ( dlcAppID != 0 ) // 팩 헤더에 적는 값이라 첫 팩 밖의 몫도 다시 굽는다
                    hasher.add( dlcAppID );
                return hasher.finish();
            }

            /**
             * @brief 팩 폴더 정리가 지울 자리 @p path 를 엽니다. 글과 링크를 푼 실제 자리가 팩 폴더 @p packRoot 아래(폴더 자신은 아니다)일 때만 값입니다.
             * @details 정리의 지우기는 이 값만 받는다(`FileUtil::removeFile` · `removeFolder` 의 `FileWriteTarget` 판) — 팩 폴더 안의 링크가 밖을 가리켜도 판정한 폴더 핸들 기준으로 지워 밖을 건드리지 않는다.
             */
            [[nodiscard]] static expected<FileWriteTarget> openTargetInside( const ResolvedFolder& packRoot, const AbsolutePath& path )
            {
                expected<FileWriteTarget> target  = FileWriteTarget::open( path );
                const bool                bInside = target.has_value() && target->isUnder( packRoot, RootInclusion::ExcludeRoot );
                if ( bInside )
                    return target;
                SW_LOG_ERROR_ID( "PackCooker.PackSweepRefused", "팩 쿠킹: '%#' 는 열 수 없거나 팩 폴더 '%#' 밖이라 지우지 않는다", path.str(), packRoot._path.str() );
                return unexpected( Error{ Error::Type::AccessDenied, "the removal target is not inside the pack folder", path.str() } );
            }

            /** @brief 팩 경로 @p packPath 의 도메인 이름 줄기(소문자)입니다 — 파일 이름의 첫 `.` 앞이다(`<줄기>.pack` · `<줄기>.<청크>.<번호>.pack`, `PackCooker::makePackFileName`). */
            static string makePackStem( const string& packPath )
            {
                const string_view fileName = PathUtil::getFileNamePart( packPath );
                return StringUtil::toLower( fileName.substr( 0, fileName.find( '.' ) ) );
            }

            /** @brief 도메인 하나의 쿠킹 계획 — 담을 목록, 팩 몫, 몫마다의 청크 키(기동 필수는 빈 글, 미루는 몫은 `<도메인 줄기>.<청크>`)입니다. */
            struct PackDomainPlan
            {
                string                   _domain;
                uint32                   _dlcAppID{ 0 };    ///< 그 도메인의 모든 팩 헤더에 적는 AppID. DLC 가 아니면 0
                uint64                   _variantHash{ 0 }; ///< DLC 팩으로 옮긴(본편) · 받은(DLC) 셰이더 변형의 해시. 없으면 0 — 몫 작업의 설정 해시에 섞는다(`assignDLCShaderVariants`)
                DomainListing            _listing;
                vector<PackCooker::Part> _listPart;
                vector<string>           _listPartChunkKey;

                /** @brief 옮긴 변형 하나(전체 경로 @p variantID, 싣는 DLC @p dlcDomain)를 변형 해시에 섞습니다. */
                void mixVariant( const string& variantID, const string& dlcDomain )
                {
                    Hasher hasher;
                    hasher.add( _variantHash ).add( variantID, TextCase::Exact ).add( dlcDomain, TextCase::Exact );
                    _variantHash = hasher.finish();
                }
            };

            /** @brief 목록 @p inoutListItem 에서 팩 항목 경로가 @p path 인 항목입니다(경로 해시로 찾아 대소문자 · 구분자를 접는다). 없으면 nullptr 입니다. */
            static PackItem* findItem( vector<PackItem>& inoutListItem, string_view path )
            {
                const uint64 pathHash = PackStreamWriter::makePathHash( path );
                for ( PackItem& item : inoutListItem )
                {
                    if ( item._pathHash == pathHash )
                        return &item;
                }
                return nullptr;
            }

            /**
             * @brief 본편 도메인들이 골라 둔 DLC 몫의 셰이더 변형(`DomainListing::_listDLCVariant`)을 그 DLC 도메인의 목록으로 옮깁니다. 모든 도메인의 목록을 고른 뒤, 나누기(`planDomain`) 앞에서 부른다.
             * @details 변형은 본편 도메인의 전체 경로(`engine/shaders/bin/dx12/<파일>`)로 DLC 팩에 든다. 리플렉션도 가른다 — 본편 팩의 매니페스트는 그 키를 빼고, DLC 팩은 같은 폴더의 전체 경로로
             *          그 키만 든 덧붙임 매니페스트(`ShaderReflectionLibrary::makeDLCManifestFileName`)를 싣는다. 둘 다 스테이징의 매니페스트 하나를 읽어 고른다(`filterReflectionManifest`).
             *          옮긴 변형을 두 도메인의 `_variantHash` 에 섞는다 — 매니페스트 항목은 경로가 그대로라 몫의 경로 해시만으로는 다시 굽지 않는다.
             * @return 변형이 있는 폴더에 매니페스트가 없거나 싣는 DLC 가 굽는 도메인이 아니면 오류를 남기고 false 입니다.
             */
            [[nodiscard]] static bool assignDLCShaderVariants( vector<PackDomainPlan>& inoutListDomainPlan )
            {
                for ( PackDomainPlan& basePlan : inoutListDomainPlan )
                {
                    vector<DLCShaderVariant>& listVariant = basePlan._listing._listDLCVariant;
                    VectorUtil::sort( listVariant, []( const DLCShaderVariant& left, const DLCShaderVariant& right )
                    { return left._relativePath < right._relativePath; } ); // 목록은 폴더를 훑은 차례다 — 해시가 그 차례에 기대지 않게 세운다
                    for ( const DLCShaderVariant& variant : listVariant )
                    {
                        const string_view fileName = PathUtil::getFileNamePart( variant._relativePath );
                        const string_view folder   = string_view( variant._relativePath ).substr( 0, variant._relativePath.size() - fileName.size() ); // 끝 구분자까지
                        string            manifestPath{ folder };
                        manifestPath.append( ShaderReflectionLibrary::getManifestFileName() );
                        PackItem* const pBaseManifest = findItem( basePlan._listing._listItem, manifestPath );
                        if ( pBaseManifest == nullptr )
                        {
                            SW_LOG_ERROR_ID( "PackCooker.DLCShaderVariantNoManifest", "팩 쿠킹: %# 의 셰이더 변형 '%#' 을 DLC 가 싣는데 그 폴더의 리플렉션 매니페스트가 팩 목록에 없다 - 셰이더를 다시 굽는다", basePlan._domain,
                                             variant._relativePath );
                            return false;
                        }
                        pBaseManifest->_manifestFilter = ShaderReflectionLibrary::KeyFilter::Drop;
                        pBaseManifest->_listManifestKey.emplace_back( fileName );
                        const string variantID = AssetPaths::makeAssetID( basePlan._domain, variant._relativePath );
                        for ( const string& dlcDomain : variant._listDLC )
                        {
                            const optional<size_t> dlcPlanIndex = VectorUtil::findIndexIf( inoutListDomainPlan, [&dlcDomain]( const PackDomainPlan& plan )
                            { return StringUtil::equals( plan._domain, dlcDomain, TextCase::IgnoreCase ); } );
                            if ( dlcPlanIndex.has_value() == false )
                            {
                                SW_LOG_ERROR_ID( "PackCooker.DLCShaderVariantNoPack", "팩 쿠킹: 셰이더 변형 '%#' 을 실을 DLC %# 의 팩을 이 쿠킹이 굽지 않는다", variantID, dlcDomain );
                                return false;
                            }
                            PackDomainPlan&   dlcPlan     = inoutListDomainPlan[*dlcPlanIndex];
                            vector<PackItem>& listDLCItem = dlcPlan._listing._listItem;
                            listDLCItem.push_back( makeFileItem( variantID, variant._absPath, PackItemSource::Staged ) );
                            string extensionPath{ folder };
                            extensionPath.append( ShaderReflectionLibrary::makeDLCManifestFileName( PackCookerInternal::makeDomainStem( dlcDomain ) ) );
                            const string extensionID = AssetPaths::makeAssetID( basePlan._domain, extensionPath );
                            PackItem*    pExtension  = findItem( listDLCItem, extensionID );
                            if ( pExtension == nullptr )
                            {
                                listDLCItem.push_back( makeFileItem( extensionID, pBaseManifest->_absPath, PackItemSource::Staged ) );
                                pExtension                  = &listDLCItem.back();
                                pExtension->_manifestFilter = ShaderReflectionLibrary::KeyFilter::Keep;
                            }
                            pExtension->_listManifestKey.emplace_back( fileName );
                            basePlan.mixVariant( variantID, dlcDomain );
                            dlcPlan.mixVariant( variantID, dlcDomain );
                        }
                    }
                }
                return true;
            }

            /**
             * @brief 도메인 `inoutPlan._domain` 의 고른 목록(`collectDomainItems` · `assignDLCShaderVariants`)을 팩 몫으로 나눕니다. 담는 에셋이 놓인 청크를 @p inoutPlacedChunk(에셋 id → 청크 키)에 더합니다.
             * @details 나누기는 쿠킹 전에 정한다 — 목록과 디스크 크기만 본다. 목록은 한 번 고르고 몫마다 나눠 넘긴다. 목록 · 크기 묻기는 에셋 읽기가 아니라
             *          쿠킹 세션의 작업 밖 읽기 막기(`CookJob::recordReadInput` · `recordDiskReadInput` — `AssetIO` 읽기만 본다)에 걸리지 않는다. 몫의 경로 해시가 몫 작업의
             *          설정 해시에 들어가 파일이 생기거나 사라지거나 다른 몫의 크기가 바뀌어 경계가 옮겨지면 다시 굽는다.
             */
            [[nodiscard]] static bool planDomain( const PackConfig& config, const PackSelection& selection, const unordered_set<string>& uniqueStartupChunk, PackDomainPlan& inoutPlan,
                                                  unordered_map<string, string>& inoutPlacedChunk )
            {
                const string&                  domain  = inoutPlan._domain;
                const DomainListing&           listing = inoutPlan._listing;
                vector<PackCooker::SplitEntry> listSplitEntry;
                listSplitEntry.reserve( listing._listItem.size() );
                bool bSized = true;
                for ( const PackItem& item : listing._listItem )
                {
                    FileStat itemStat{};
                    bSized = bSized && FileUtil::tryGetFileStat( item._contentPath, itemStat );
                    listSplitEntry.push_back( PackCooker::SplitEntry{ item._relativePath, itemStat._sizeBytes } );
                }
                if ( bSized == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.PackSplitCannotSize", "Pack cook: a file of %# could not be sized to split the pack", domain );
                    return false;
                }
                unordered_map<string, string> mapAssignedChunk;
                for ( const PackItem& item : listing._listItem )
                {
                    string chunk = findAssignedChunk( selection, domain, item );
                    if ( chunk.empty() == false )
                        mapAssignedChunk.emplace( item._relativePath, std::move( chunk ) );
                }
                expected<vector<PackCooker::Part>> split = PackCooker::splitIntoParts( listSplitEntry, config._split, mapAssignedChunk );
                if ( split.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.PackSplitInvalid", "Pack cook: %# could not be split - %#", domain, split.error() );
                    return false;
                }
                inoutPlan._listPart = std::move( *split );

                // 미룬 청크는 도메인마다 따로 적는다(`<도메인 줄기>.<청크>`) — 목록이 도메인 기본 팩에 담겨 한 게임만 구워도 다른 도메인의 목록이 남는다. 기동 필수 청크는 빈 글이다.
                for ( const PackCooker::Part& part : inoutPlan._listPart )
                {
                    if ( ContainerUtil::contains( uniqueStartupChunk, part._chunk ) )
                        inoutPlan._listPartChunkKey.emplace_back();
                    else
                        StringBuilder<constant::buffer::kMax256>::emplaceFormatTo( inoutPlan._listPartChunkKey, "%#.%#", PackCookerInternal::makeDomainStem( domain ), part._chunk );
                }
                for ( const PackItem& item : listing._listItem )
                {
                    for ( size_t partIndex = 0; partIndex < inoutPlan._listPart.size(); ++partIndex )
                    {
                        if ( inoutPlan._listPart[partIndex].contains( item._pathHash ) )
                            inoutPlacedChunk.emplace( AssetPaths::makeAssetID( domain, item._relativePath ), inoutPlan._listPartChunkKey[partIndex] );
                    }
                }
                return true;
            }

            /**
             * @brief 씬마다 마운트할 청크를 담은 목록(청크 칸은 비움)을 만듭니다. 씬마다 닿는 에셋이 기동 필수거나 그 씬의 청크에 놓였는지 보고, 빠지면 쿠킹 오류다
             *        (그 씬을 열 때 에셋을 찾지 못한다 — `PackSceneChunkPlan::findUncovered`).
             */
            [[nodiscard]] static bool tryMakeSceneManifest( const PackSelection& selection, const unordered_map<string, string>& mapPlacedChunk, PackChunkManifest& outManifest )
            {
                vector<PackSceneEntry>                       listScene = PackSceneChunkPlan::makeSceneChunks( selection._listSceneReach, mapPlacedChunk );
                const vector<PackSceneChunkPlan::ChunkIssue> listIssue = PackSceneChunkPlan::findUncovered( selection._listSceneReach, mapPlacedChunk, listScene );
                for ( const PackSceneChunkPlan::ChunkIssue& gap : listIssue )
                {
                    SW_LOG_ERROR_ID( "PackCooker.SceneChunkGap", "Pack cook: scene '%#' uses '%#' but it is in chunk '%#' - neither a startup chunk nor one the scene mounts", gap._sceneID, gap._assetID,
                                     gap._chunk );
                }
                if ( listIssue.empty() == false )
                    return false;
                for ( PackSceneEntry& entry : listScene )
                {
                    if ( outManifest.addScene( std::move( entry ), "cook" ) == false )
                        return false;
                }
                return true;
            }

            /**
             * @brief 도메인 @p domain 의 청크 목록 항목(`PackChunkManifest::kEntryName`)과 서명 항목을 @p outListItem 에 만듭니다. 미루는 청크도 씬도 없으면 아무것도 만들지 않습니다.
             * @details 도메인의 미루는 청크 팩이 이미 `chunks/` 에 있어야 한다(크기 · 요약을 디스크의 파일로 센다). @p outHash 는 항목 바이트의 해시이고 첫 팩 작업의 설정 해시에
             *          섞어, 청크 팩이나 서명이 바뀌면 기본 팩을 다시 굽는다(ES256 서명은 매번 달라 서명 쿠킹은 늘 다시 굽는다).
             */
            [[nodiscard]] static bool tryMakeManifestItems( const PackCooker::CookParams& params, const string& domain, const PackChunkManifest& sceneManifest,
                                                            const unordered_map<string, vector<string>>& mapChunkPack, vector<PackItem>& outListItem, uint64& outHash )
            {
                StringBuilder<constant::buffer::kMax256> chunkPrefix;
                chunkPrefix.appendFormat( "%#.", PackCookerInternal::makeDomainStem( domain ) );
                PackChunkManifest manifest = sceneManifest;
                for ( const auto& [chunk, listName] : mapChunkPack )
                {
                    if ( StringUtil::startsWith( chunk, chunkPrefix.view() ) == false )
                        continue;
                    if ( params._pDigestProvider == nullptr )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.ChunkDigestProviderMissing", "Pack cook: deferred chunks need a SHA-256 provider for the chunk manifest but no INetSecurityProvider is published (GameFramework is not loaded)" );
                        return false;
                    }
                    vector<string> listPackName = listName;
                    VectorUtil::sort( listPackName );
                    PackChunkManifest::Files files{ chunk, {} };
                    for ( const string& packName : listPackName )
                    {
                        // 받는 쪽(웹)이 받은 바이트를 견줄 크기 · SHA-256 이다. 캐시로 건너뛴 팩도 디스크의 파일로 센다.
                        PackChunkPackFile    pack{ packName };
                        const AbsolutePath   packPath = params._packOutputDir.join( PackFolderLayout::kChunkFolder ).join( packName );
                        vector<uint8>        fileBytes;
                        const expected<void> read = FileUtil::readFile( packPath, fileBytes );
                        if ( read.has_value() == false )
                        {
                            SW_LOG_ERROR_ID( "PackCooker.ChunkPackUnreadable", "Pack cook: chunk pack %# could not be read for the chunk manifest - %#", packPath.str(), read.error() );
                            return false;
                        }
                        pack._sizeBytes = fileBytes.size();
                        if ( PackReader::tryComputeDigest( *params._pDigestProvider, fileBytes.data(), pack._sizeBytes, pack._sha256 ) == false )
                        {
                            SW_LOG_ERROR_ID( "PackCooker.ChunkPackDigestFailed", "Pack cook: the SHA-256 of chunk pack %# (%# bytes) could not be computed - a chunk pack must stay under 2 GiB", packPath.str(),
                                             pack._sizeBytes );
                            return false;
                        }
                        // 서명 채널이 이 청크를 열 색인 요약이다. 같은 버퍼에서 세어 파일 요약과 다른 판을 보지 않는다.
                        if ( PackReader::tryComputeIndexDigest( *params._pDigestProvider, fileBytes.data(), pack._sizeBytes, pack._indexSHA256 ) == false )
                        {
                            SW_LOG_ERROR_ID( "PackCooker.ChunkPackIndexDigestFailed", "Pack cook: chunk pack %# has no block hash table or a broken header - its index digest could not be computed (cook it again)",
                                             packPath.str() );
                            return false;
                        }
                        files._listPack.push_back( std::move( pack ) );
                    }
                    if ( manifest.addChunk( std::move( files ), "cook" ) == false )
                        return false;
                }

                const PackChunkManifest domainManifest = PackCooker::makeDomainChunkManifest( manifest, domain );
                if ( domainManifest.getChunks().empty() && domainManifest.getScenes().empty() )
                    return true;
                vector<uint8> bytes;
                string        signatureHex;
                if ( PackCooker::tryMakeChunkManifestBytes( domainManifest, params._pSigner, bytes, signatureHex ) == false )
                    return false;
                const string text{ StringUtil::viewBytes( bytes ) };
                outListItem.push_back( makeGeneratedItem( PackChunkManifest::kEntryName, text ) );
                if ( signatureHex.empty() == false )
                    outListItem.push_back( makeGeneratedItem( PackChunkManifest::kSignatureEntryName, signatureHex ) );
                Hasher hasher;
                hasher.add( text, TextCase::Exact ).add( signatureHex, TextCase::Exact );
                outHash = hasher.finish();
                return true;
            }

            /** @brief 도메인 @p domain 팩의 마운트 우선순위입니다 — 설정의 검색 차례(`AssetSearchOrder`)다. 목록이 틀렸거나 도메인이 없으면 오류를 남기고 0 입니다(차례 없는 팩을 굽지 않는다). */
            [[nodiscard]] static int32 findMountPriority( const PackCooker::CookParams& params, const string& domain )
            {
                const expected<AssetSearchOrder> order = AssetSearchOrder::make( params._listSearchPriority );
                if ( order.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "PackCooker.MountPriorityMissing", "Pack cook: EngineConfig.json - %# - the %# pack has no mount order", order.error(), domain );
                    return 0;
                }
                const optional<int32> priority = order->findPriority( domain );
                if ( priority.has_value() )
                    return *priority;
                SW_LOG_ERROR_ID( "PackCooker.MountPriorityMissing", "Pack cook: EngineConfig.json _listAssetSearchPriority has no entry for the %# pack - its mount order is unknown", domain );
                return 0;
            }

            /**
             * @brief 도메인 @p domainPlan 의 팩 몫 하나(@p part)를 @p outputPath 에 씁니다. 작업 범위 안에서 부른다. 단계별 시간은 @p inoutTiming 에 더한다.
             * @details 목록(`PackDomainPlan::_listing`)은 나누기가 한 번 고른 것을 받아 이 몫의 경로 해시만 담는다 — 목록이 바뀌면 몫의 경로 해시가 설정 해시에 들어 있어 다시 굽는다.
             *          첫 팩(기본 청크 0 번)은 도메인 전체의 정체성 색인과 청크 목록(@p listManifestItem — `tryMakeManifestItems`)을 함께 담는다.
             *          @p pBlockDigestProvider 가 있으면(미루는 청크) 블록 해시 표를 쓴다. 청크 목록이 색인 요약을 들어 서명 채널이 이 팩을 신뢰로 연다(`PackManager::mountChunkPack`).
             */
            static CookCache::StreamedResult cookDomainPack( const PackConfig& config, const PackCooker::CookParams& params, const PackSelection& selection, const PackDomainPlan& domainPlan, const AbsolutePath& outputPath, const PackCooker::Part& part,
                                                             const vector<PackItem>& listManifestItem, INetSecurityProvider* pBlockDigestProvider, PackCookTiming& inoutTiming )
            {
                constexpr CookCache::StreamedResult kFailed{ CookOutputResult::Failed, 0 };
                const string&                       domain  = domainPlan._domain;
                const DomainListing&                listing = domainPlan._listing;

                PackWriterDesc writerDesc;
                config._compression.applyTo( writerDesc );
                writerDesc._layoutMode       = config._layout._mode;
                writerDesc._maxHolePercent   = static_cast<uint32>( config._layout._maxHolePercent );
                writerDesc._previousPackPath = outputPath; // 덮어쓸 팩이 앞 빌드다(`Slot` 이 안 바뀐 항목의 자리를 지킨다). 없으면 첫 배치다
                writerDesc._mountDomain      = domain;     // 형제 팩도 같은 도메인을 적는다 — 리더는 그대로 붙이고 마운트가 겹침을 거절한다
                writerDesc._dlcAppID         = domainPlan._dlcAppID;
                writerDesc._pDigestProvider  = pBlockDigestProvider;
                writerDesc._mountPriority    = findMountPriority( params, domain );
                if ( writerDesc._mountPriority <= 0 )
                    return kFailed;

                // 카탈로그 참조 규칙 — 표도 이 작업의 입력이다(에셋 읽기). 못 읽으면 검사 없이 굽지 않는다.
                const shared_ptr<const DataCatalogReferenceRules> pReferences = DataCatalogReferenceRules::load();
                if ( pReferences == nullptr )
                    return kFailed;
                const DataCatalogReferenceRules& references = *pReferences;
                vector<PackItem>                 listItem;
                for ( const PackItem& item : listing._listItem )
                {
                    if ( part.contains( item._pathHash ) )
                        listItem.push_back( item );
                }
                if ( part.isFirstPack() )
                {
                    // 정체성 규칙 — 도메인의 GUID → 팩 안 경로 색인을 첫 팩에 담는다(`AssetPackIndex`). 못 읽으면 색인 없이 굽지 않는다.
                    AssetIdentityRules identityRules;
                    AssetPackIndex     identityIndex;
                    if ( AssetIdentityProjectRules::load( ProcessRoots::get()._project, identityRules ) == false )
                        return kFailed;
                    for ( const PackItem& item : listing._listItem ) // 색인은 도메인 전체다 — 다른 몫에 담긴 원본도 센다
                    {
                        if ( item._source == PackItemSource::Source && addPackedIdentity( identityRules, domain, item, identityIndex ) == false )
                            return kFailed;
                        // 정체성 대체 줄은 색인이 나른다 — 런타임은 색인만 합친다.
                        const bool bRedirectTable = item._source == PackItemSource::Source && item._relativePath == AssetRedirect::kFileName;
                        if ( bRedirectTable && addIdentityRedirects( item, identityIndex ) == false )
                            return kFailed;
                    }
                    // 닿았지만 이 대상이 싣지 않는 원본(셰이더 원본, 전용 서버의 텍스처)도 줄은 싣는다 — 줄이 없으면 그것을 가리키는 GUID 참조가 풀리지 않아 읽기가 진다.
                    for ( const PackItem& item : listing._listReferencedExcluded )
                    {
                        string                    assetID = AssetPaths::makeAssetID( domain, item._relativePath );
                        const optional<AssetGUID> guid    = identityRules.readIdentity( item._absPath, assetID, &AssetIO::readTextFile );
                        if ( guid.has_value() )
                            identityIndex._listEntry.push_back( AssetIndexEntry{ *guid, std::move( assetID ) } );
                    }
                    const expected<string> indexText = identityIndex.makeText( domain );
                    if ( indexText.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.PackCookIndexInvalid", "Pack cook: %# asset index - %#", domain, indexText.error() );
                        return kFailed;
                    }
                    listItem.push_back( makeGeneratedItem( AssetPackIndex::kFileName, *indexText ) );
                    // 머티리얼 태그 색인도 도메인 전체로 첫 팩에 담는다 — 배포 실행이 읽지 않은 머티리얼을 키워드 · 셰이더 · 패스로 찾는다(`MaterialTagIndex`).
                    const expected<string> materialIndexText = makeMaterialTagIndexText( identityRules, domain, params, listing._listItem );
                    if ( materialIndexText.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "PackCooker.PackCookMaterialIndexInvalid", "Pack cook: %# material index - %#", domain, materialIndexText.error() );
                        return kFailed;
                    }
                    listItem.push_back( makeGeneratedItem( MaterialTagIndex::kFileName, *materialIndexText ) );
                }

                PackStreamWriter::WriteResult writeResult;
                listItem.insert( listItem.end(), listManifestItem.begin(), listManifestItem.end() ); // 첫 팩에만 넘어온다
                if ( writePackItems( writerDesc, outputPath, params, selection, references, listItem, inoutTiming, writeResult ) == false )
                    return kFailed;
                // 나누기의 어림은 압축 전 · 펼치기 전 크기다 — 데이터 상속을 펼친 글이 커져 한도를 넘었으면 오류로 멈춘다(한도는 FAT32 같은 바깥 상한이라 넘긴 팩은 못 싣는다).
                if ( writeResult._fileSize > config._split._maxPackBytes )
                {
                    SW_LOG_ERROR_ID( "PackCooker.PackOverSplitLimit", "Pack cook: %# is %# bytes - over the %#-byte split limit (expanded text grew past the estimate); lower _split._maxPackBytes or add a chunk rule",
                                     outputPath.str(), writeResult._fileSize, config._split._maxPackBytes );
                    return kFailed;
                }
                inoutTiming._write.add( writeResult._stats );
                SW_LOG_INFO_ID( "PackCooker.PackCookWroteFiles", "Pack cook: wrote %# (%# files, %# bytes before compression)", outputPath.str(), writeResult._stats._entryCount,
                                writeResult._stats._inputBytes );
                return CookCache::StreamedResult{ CookOutputResult::Written, writeResult._contentHash };
            }

            /**
             * @brief 원본 @p sizeBytes 바이트 항목(@p relativePath)이 팩에서 차지할 크기의 어림입니다 — 페이로드를 섹터(`kPackSectorAlignment`)로 올리고 FAT 줄 · 블록 표 줄(가장 작은 블록 기준) ·
             *        경로를 더한다. 압축은 세지 않는다(줄기만 하므로 위로 어림이다). 데이터 상속을 펼친 글은 커질 수 있어 쓰기 끝의 크기 확인(`cookDomainPack`)이 마지막 문이다.
             */
            static uint64 estimateEntryPackBytes( string_view relativePath, uint64 sizeBytes )
            {
                const uint64 sector     = kPackSectorAlignment;
                const uint64 blockCount = ( sizeBytes + kPackMinBlockSize - 1 ) / kPackMinBlockSize;
                return ( sizeBytes + sector - 1 ) / sector * sector + sizeof( PackFileEntryOnDisk ) + blockCount * sizeof( PackBlockEntryOnDisk ) + relativePath.size() + 1;
            }

            /** @brief 등록된 뿌리를 @p outListAssetID 끝에 더합니다(등록 순서). */
            static void appendRoots( vector<string>& outListAssetID )
            {
                for ( const AssetCookRoot* pRoot : AssetCookRoot::getEntries().getItems() )
                {
                    outListAssetID.emplace_back( pRoot->_assetID );
                }
            }

            /** @brief 도메인(`game/dlc_winter`)의 줄기(`game_dlc_winter` — 팩 파일 이름과 같은 납작한 이름)입니다. */
            static string makeDomainStem( string_view domain )
            {
                string stem{ PathRules::trimTrailingSlashes( PathUtil::normalizePath( domain ).str() ) };
                std::replace( stem.begin(), stem.end(), '/', '_' );
                return stem;
            }
        };
    } // namespace

    bool PackCooker::removeStalePacks( const AbsolutePath& packOutputDir, const vector<string>& listWrittenPath, const PackSweepScope scope )
    {
        // 쓴 팩이 없는 쿠킹은 이 폴더에 남길 것을 모른다 — 지우지 않는다.
        if ( listWrittenPath.empty() )
            return true;
        // 소유 증거는 지난 쿠킹이 이 폴더에 남긴 빌드 기록이다. 없으면 쿠커가 쓰던 폴더인지 알 수 없어(잘못 준 `--pack-dir`) 지우지 않는다 — 첫 쿠킹의 폴더에는 지울 옛 팩도 없다.
        const AbsolutePath recordPath = packOutputDir.join( PackBuildRecord::kFileName );
        vector<uint8>      recordBytes;
        PackBuildRecord    record;
        const bool         bRecordRead = FileUtil::isRegularFile( recordPath ) && FileUtil::readFile( recordPath, recordBytes ).has_value();
        if ( bRecordRead == false || record.readFromBytes( recordBytes.data(), recordBytes.size(), recordPath.str() ) == false )
        {
            SW_LOG_INFO_ID( "PackCooker.PackFolderNotSwept", "팩 쿠킹: '%#' 에 지난 쿠킹의 빌드 기록 %# 이 없어 옛 팩을 지우지 않는다", packOutputDir.str(), PackBuildRecord::kFileName );
            return true;
        }
        // 대소문자를 가리지 않는 파일 시스템에서 방금 쓴 팩을 옛 팩으로 보지 않게 소문자로 견준다.
        unordered_set<string> uniqueWritten;
        unordered_set<string> uniqueWrittenStem; // 쓴 도메인의 이름 줄기 — `<줄기>.pack` · `<줄기>.<청크>.<번호>.pack`
        for ( const string& writtenPath : listWrittenPath )
        {
            uniqueWritten.insert( StringUtil::toLower( writtenPath ) );
            uniqueWrittenStem.insert( PackCookerInternal::makePackStem( writtenPath ) );
        }
        vector<AbsolutePath> listPackFile;
        vector<AbsolutePath> listFolder;
        const bool           bListed = FileUtil::collectFiles( packOutputDir, ".pack", listPackFile, ScanDepth::Recursive ) && FileUtil::collectFolders( packOutputDir, listFolder, ScanDepth::TopOnly );
        if ( bListed == false )
        {
            SW_LOG_ERROR_ID( "PackCooker.PackFolderNotListed", "팩 쿠킹: 옛 팩을 지우려고 '%#' 를 훑지 못했다", packOutputDir.str() );
            return false;
        }
        // 가두기 판정을 지난 값으로 하나씩 지운다. 평소 0 개이고 옛 배치가 남았을 때만 수십 개다.
        const ResolvedFolder packRoot    = ResolvedFolder::resolve( packOutputDir );
        bool                 bAllRemoved = true;
        for ( const AbsolutePath& packPath : listPackFile )
        {
            string relativePath;
            if ( PathUtil::tryMakePathUnderRoot( packOutputDir.str(), packPath.str(), relativePath ) == false )
                continue;
            const bool bOtherDomain = scope == PackSweepScope::WrittenDomains && ContainerUtil::contains( uniqueWrittenStem, PackCookerInternal::makePackStem( relativePath ) ) == false;
            if ( bOtherDomain || ContainerUtil::contains( uniqueWritten, StringUtil::toLower( relativePath ) ) )
                continue;
            const expected<FileWriteTarget> target = PackCookerInternal::openTargetInside( packRoot, packPath );
            if ( target.has_value() && FileUtil::removeFile( *target ).has_value() )
                SW_LOG_INFO_ID( "PackCooker.PackCookRemovedStale", "팩 쿠킹: 이번 쿠킹이 쓰지 않은 옛 팩 '%#' 를 지웠다", packPath.str() );
            else
                bAllRemoved = false;
        }
        // 굽지 않게 된 도메인 · 청크의 폴더는 빈 채 남는다. 파일이 하나도 없는 폴더만 지운다(팩이 아닌 파일이 있으면 둔다).
        for ( const AbsolutePath& folder : listFolder )
        {
            vector<AbsolutePath> listFile;
            if ( FileUtil::collectFiles( folder, "", listFile, ScanDepth::Recursive ) == false || listFile.empty() == false )
                continue;
            const expected<FileWriteTarget> target = PackCookerInternal::openTargetInside( packRoot, folder );
            if ( target.has_value() && FileUtil::removeFolder( *target ).has_value() )
                SW_LOG_INFO_ID( "PackCooker.PackFolderRemovedEmpty", "팩 쿠킹: 빈 폴더 '%#' 를 지웠다", folder.str() );
            else
                bAllRemoved = false;
        }
        return bAllRemoved;
    }

    string PackCooker::makePackFileName( string_view domain, string_view chunk, uint32 number )
    {
        string name{ PathRules::trimTrailingSlashes( PathUtil::normalizePath( domain ).str() ) };
        std::replace( name.begin(), name.end(), '/', '_' );
        // 기본 청크 0 번은 예전 이름 그대로다 — 배포 스크립트(`Scripts/packaging/build_package.py`) · 도구가 아는 이름이고 나누지 않는 도메인이 대부분이다.
        if ( chunk.empty() == false )
            name.append( "." ).append( chunk );
        if ( chunk.empty() == false || number > 0 )
            StringBuilder<>::appendFormatTo( name, ".%#", number );
        name += ".pack";
        return name;
    }

    uint64 PackCooker::estimateFixedPackBytes()
    {
        return sizeof( PackHeader ) + kPackSectorAlignment;
    }

    expected<vector<PackCooker::Part>> PackCooker::splitIntoParts( const vector<SplitEntry>& listEntry, const PackSplitSettings& split, const unordered_map<string, string>& mapAssignedChunk )
    {
        // 청크 이름 표 — 기본(빈 글), 이름 붙은 패턴 청크(규칙 순서), 씬 청크(이름순).
        vector<string> listChunkName{ string{} };
        for ( const PackChunkRule& rule : split._listChunkRule )
        {
            listChunkName.push_back( rule._name );
        }
        {
            vector<string> listAssigned;
            for ( const auto& [relativePath, chunk] : mapAssignedChunk )
            {
                VectorUtil::addUnique( listAssigned, chunk );
            }
            VectorUtil::sort( listAssigned );
            for ( const string& chunk : listAssigned )
            {
                for ( const PackChunkRule& rule : split._listChunkRule )
                {
                    if ( StringUtil::equals( rule._name, chunk, TextCase::IgnoreCase ) )
                        return unexpected( Error{ Error::Type::InvalidArgument, "a scene chunk has the name of a pack chunk rule", chunk } );
                }
                listChunkName.push_back( chunk );
            }
        }
        // 청크 이름은 파일 이름의 한 마디다. 설정 읽기와 같은 검사(`PackSplitSettings::validate`)로, 설정 파일을 거치지 않은 나누기 설정도 거절한다.
        const expected<void> namesValid = ValidationContext::validateToExpected( split, "PackConfig _split" );
        if ( namesValid.has_value() == false )
            return unexpected( namesValid.error() );

        // 청크마다(기본이 먼저, 그다음 규칙 순서) 항목을 경로 해시 순으로 놓는다.
        struct Placed
        {
            uint64 _pathHash{ 0 };
            uint64 _sizeBytes{ 0 };
        };
        vector<vector<Placed>> listChunkPlaced( listChunkName.size() );
        for ( const SplitEntry& entry : listEntry )
        {
            size_t chunkIndex = 0;
            for ( size_t ruleIndex = 0; ruleIndex < split._listChunkRule.size() && chunkIndex == 0; ++ruleIndex )
            {
                if ( AssetImportRules::matchesAnyPathPattern( split._listChunkRule[ruleIndex]._listPattern, entry._relativePath ) )
                    chunkIndex = ruleIndex + 1;
            }
            if ( chunkIndex == 0 )
            {
                const auto itAssigned = mapAssignedChunk.find( entry._relativePath );
                if ( itAssigned != mapAssignedChunk.end() )
                {
                    const optional<size_t> assignedIndex = VectorUtil::findIndex( listChunkName, itAssigned->second ); // 이름 표를 이 맵으로 지어 늘 있다
                    chunkIndex                           = *assignedIndex;
                }
            }
            listChunkPlaced[chunkIndex].push_back( Placed{ PackStreamWriter::makePathHash( entry._relativePath ), PackCookerInternal::estimateEntryPackBytes( entry._relativePath, entry._sizeBytes ) } );
        }

        // 몫의 예산은 한도에서 팩 하나의 고정 크기를 뺀 것이다. 항목 크기는 팩 안 어림이다(섹터 패딩 · 색인 줄).
        const uint64           budget = split._maxPackBytes > estimateFixedPackBytes() ? split._maxPackBytes - estimateFixedPackBytes() : 0;
        expected<vector<Part>> listPart{ std::in_place };
        for ( size_t chunkIndex = 0; chunkIndex < listChunkPlaced.size(); ++chunkIndex )
        {
            vector<Placed>& listPlaced = listChunkPlaced[chunkIndex];
            if ( listPlaced.empty() && chunkIndex > 0 )
                continue; // 빈 이름 청크는 팩을 만들지 않는다. 기본 청크 0 번은 늘 있다(마운트 도메인 · 정체성 색인)
            VectorUtil::sort( listPlaced, []( const Placed& left, const Placed& right )
            { return left._pathHash < right._pathHash; } );
            Part part;
            part._chunk = listChunkName[chunkIndex];
            for ( const Placed& placed : listPlaced )
            {
                const bool bOverLimit = part._listPathHash.empty() == false && placed._sizeBytes > budget - MathUtil::min( part._packBytes, budget );
                if ( bOverLimit )
                {
                    Part next;
                    next._chunk  = part._chunk;
                    next._number = part._number + 1;
                    listPart->push_back( std::move( part ) );
                    part = std::move( next );
                }
                part._listPathHash.push_back( placed._pathHash );
                part._packBytes += placed._sizeBytes;
            }
            listPart->push_back( std::move( part ) );
        }
        return listPart;
    }

    bool PackCooker::isStrippedShaderVariant( const PackShaderBinaryMap& mapRequested, const unordered_set<string>& uniqueIncluded, const string& assetID )
    {
        return ContainerUtil::contains( mapRequested, assetID ) && isRequestedByReachedOrigin( mapRequested, uniqueIncluded, assetID ) == false;
    }

    bool PackCooker::isRequestedByReachedOrigin( const PackShaderBinaryMap& mapRequested, const unordered_set<string>& uniqueIncluded, const string& assetID )
    {
        const auto requestIt = mapRequested.find( assetID );
        return requestIt != mapRequested.end() && ShaderCookRequest::isAnyOriginReached( requestIt->second._listOrigin, uniqueIncluded );
    }

    vector<string> PackCooker::findShaderVariantDLCs( const PackShaderBinaryMap& mapRequested, const unordered_set<string>& uniqueIncluded, const unordered_set<string>& uniqueBaseIncluded, const string& binaryID )
    {
        const auto requestIt = mapRequested.find( binaryID );
        if ( requestIt == mapRequested.end() || ShaderCookRequest::isAnyOriginReached( requestIt->second._listOrigin, uniqueBaseIncluded ) )
            return {};
        return PackCookerInternal::collectOriginDLCs( requestIt->second, uniqueIncluded );
    }

    vector<string> PackCooker::findMissingReleasedShaderVariants( const PackShaderBinaryMap& mapRequested, const unordered_set<string>& uniqueIncluded, const unordered_set<string>& uniqueBaseIncluded,
                                                                  string_view dlcDomain, const vector<PackContentEntry>& listReleasedEntry )
    {
        unordered_set<PathKey> uniqueReleased;
        for ( const PackContentEntry& entry : listReleasedEntry )
        {
            uniqueReleased.insert( PackContentEntry::makePathKey( entry._path ) );
        }
        const string   dlcDomainText{ dlcDomain };
        vector<string> listMissing;
        for ( const auto& [binaryID, binary] : mapRequested )
        {
            // 본편 팩이 싣는 변형만 본다 — DLC 제 도메인의 셰이더와 DLC 만 요청한 변형은 DLC 팩이 싣는다.
            const bool bBasePacked = AssetPaths::findDLCDomain( binaryID ).empty() && ShaderCookRequest::isAnyOriginReached( binary._listOrigin, uniqueBaseIncluded );
            if ( bBasePacked == false || ContainerUtil::contains( uniqueReleased, PackContentEntry::makePathKey( binaryID ) ) )
                continue;
            if ( VectorUtil::contains( PackCookerInternal::collectOriginDLCs( binary, uniqueIncluded ), dlcDomainText ) )
                listMissing.push_back( binaryID );
        }
        VectorUtil::sort( listMissing );
        return listMissing;
    }

    string PackCooker::makeRecordID( string_view target, string_view cookedDir, string_view packName )
    {
        // 기록 자리는 프리셋(Debug · Release · Shipping)이 함께 쓰고 팩의 입력(스테이징)은 프리셋마다 다르다 — 스테이징 경로의 해시로 기록을 가른다(헤더 주석).
        const string normalizedCookedDir = PathUtil::normalizePath( cookedDir ).str();
        const string stagingKey          = HexUtil::encodeUint64( Hash::compute( normalizedCookedDir, TextCase::Exact ) );
        return PathUtil::joinPath( PathUtil::joinPath( PathUtil::joinPath( "packs", target ), stagingKey ), packName );
    }

    bool PackCooker::shouldIncludeFile( string_view relativePath, PackItemSource source, const PackConfig& config, string_view shaderFolder, BuildTarget buildTarget )
    {
        // 그 타깃의 런타임은 같은 표로 이 종류를 읽지 않는다(`AssetPaths::setHostTarget`).
        if ( AssetPaths::isExcludedForTarget( buildTarget, relativePath ) )
            return false;

        const string              normalized = PathUtil::normalizePath( relativePath ).str();
        const vector<string_view> listFolder = StringUtil::split( PathUtil::getFolderPart( normalized ), "/", StringUtil::kSplitDropEmpty );
        if ( source != PackItemSource::Source )
            return PackCookerInternal::isOtherBackendShaderBinary( normalized, shaderFolder ) == false;

        // 임포트 원본은 도메인의 `raw` 폴더라 훑지 않는다. 배포 폴더에 원본을 두는 팩 포함 폴더(음성)만 원본 · 산출물(`<줄>.visemes.xml`) 밖의 장부를 뺀다(판정은 정체성 규칙의 것).
        for ( const AssetImportedFolder& imported : engine::EngineScopeUtil::getSubsystem<EngineDefaultAssetsSubsystem>().getIdentityRules()._listImportedFolder )
        {
            if ( imported.isExcludedFromPack( normalized ) )
                return false;
        }
        for ( const string& directory : config._listGlobalExcludeFolder )
        {
            if ( PackCookerInternal::containsFolder( listFolder, directory ) )
                return false;
        }
        if ( AssetImportRules::matchesAnyPathPattern( config._listGlobalExcludePattern, normalized ) )
            return false;

        for ( const PackExcludeRule& rule : config._listRule )
        {
            for ( const string& directory : rule._listExcludeFolder )
            {
                const bool bTopMatches = listFolder.empty() == false && StringUtil::equals( listFolder.front(), directory, TextCase::IgnoreCase );
                const bool bExcluded   = rule.getDepth() == ScanDepth::Recursive ? PackCookerInternal::containsFolder( listFolder, directory ) : bTopMatches;
                if ( bExcluded )
                    return false;
            }
            if ( AssetImportRules::matchesAnyPathPattern( rule._listExcludePattern, normalized ) )
                return false;
        }

        if ( config._bExcludeRawShaderSource && ShaderSourceAsset::isRawSource( normalized ) )
            return false;

        return PackCookerInternal::isOtherBackendShaderBinary( normalized, shaderFolder ) == false;
    }

    PackChunkManifest PackCooker::makeDomainChunkManifest( const PackChunkManifest& manifest, string_view domain )
    {
        StringBuilder<constant::buffer::kMax256> chunkPrefix;
        chunkPrefix.appendFormat( "%#.", PackCookerInternal::makeDomainStem( domain ) );
        PackChunkManifest domainManifest;
        // 원본이 이미 겹침 없는 목록이라 고른 부분도 겹치지 않는다.
        for ( const PackChunkManifest::Files& files : manifest.getChunks() )
        {
            if ( StringUtil::startsWith( files._name, chunkPrefix.view() ) )
                (void)domainManifest.addChunk( files, "cook" );
        }
        for ( const PackSceneEntry& entry : manifest.getScenes() )
        {
            if ( AssetPaths::isUnderDomain( entry._sceneID, domain ) )
                (void)domainManifest.addScene( entry, "cook" );
        }
        return domainManifest;
    }

    bool PackCooker::tryMakeChunkManifestBytes( const PackChunkManifest& manifest, const PackPatchSigner* pSigner, vector<uint8>& outBytes, string& outSignatureHex )
    {
        manifest.makeBytes( outBytes );
        outSignatureHex.clear();
        // 서명은 담는 바이트 그대로에 건다(읽는 쪽이 같은 바이트를 확인한다).
        const string_view payload = StringUtil::viewBytes( outBytes );
        if ( pSigner != nullptr && PackSignature::trySign( pSigner->getProvider(), pSigner->getPrivateKeyPEM().reveal(), payload, outSignatureHex ) == false )
        {
            SW_LOG_ERROR_ID( "PackCooker.ChunkManifestUnsigned", "Pack cook: a chunk manifest could not be signed - check the private key is an ES256 (P-256) PKCS#8 PEM" );
            return false;
        }
        return true;
    }

    bool PackCooker::collectReachedAssets( const PackConfig& engineConfig, const CookParams& params, unordered_set<string>& outUniqueReached )
    {
        outUniqueReached.clear();
        const bool bFoldersGiven = params._projectRoot.empty() == false && params._contentRoot.empty() == false && params._shaderFolder.empty() == false;
        if ( bFoldersGiven == false )
        {
            SW_LOG_ERROR_ID( "PackCooker.PackDependencyNeedsContent", "Pack reach needs the project root, the content root and a shader folder" );
            return false;
        }
        PackCookerInternal::PackCookPlan plan;
        if ( PackCookerInternal::prepareCook( engineConfig, params, CookJobDesc::make( CookerID::PackGameRules, 0 ), plan ) == false )
            return false;
        const CookJob                            reachJob{ CookJobDesc::make( CookerID::PackDependency, 0 ) };
        PackCookerInternal::PackDependencyInputs inputs;
        if ( PackCookerInternal::loadReachInputs( plan._config, params, plan._listDomain, plan._gamePackLists, inputs ) == false )
            return false;
        PackDependencySet::Graph graph( inputs._properties, DataCatalogKeyTable::makeBuilt(), plan._config._cookRules, inputs._files, inputs._source );
        PackDependencySet        reach;
        if ( PackCookerInternal::collectReach( graph, reach ) == false )
            return false;
        outUniqueReached = std::move( reach._uniqueIncluded );
        return true;
    }

    bool PackCooker::cookAllPacks( const PackConfig& engineConfig, const CookParams& params, const CookCache& cookCache, uint32& outPackCount )
    {
        outPackCount             = 0;
        const bool bMissingParam = params._projectRoot.empty() || params._contentRoot.empty() || params._cookedDir.empty() || params._packOutputDir.empty() || params._shaderFolder.empty() ||
                                   params._platformID.empty();
        if ( bMissingParam )
        {
            SW_LOG_ERROR_ID( "PackCooker.PackCookNeedsContent", "Pack cook needs the project root, the content root, --cooked-dir, --pack-dir, a shader folder and a platform id" );
            return false;
        }

        StringBuilder<constant::buffer::kMax128> targetBuilder;
        targetBuilder.appendFormat( "%#-%#", BuildTargetInfo::getName( params._buildTarget ), params._shaderFolder );
        CookJobDesc desc = CookJobDesc::make( CookerID::Pack, 0, targetBuilder.view() ); // 설정 해시는 게임 규칙을 합친 뒤 채운다

        PackCookerInternal::PackCookPlan plan; // 게임마다 팩 목록을 한 번 읽어 고르기까지 쓴다
        if ( PackCookerInternal::prepareCook( engineConfig, params, CookJobDesc::make( CookerID::PackGameRules, 0, desc._target ), plan ) == false )
            return false;
        const vector<string>& listDomain = plan._listDomain;
        const PackConfig&     config     = plan._config;

        const expected<uint64> settingsHash = PackCookerInternal::computeSettingsHash( config, params );
        if ( settingsHash.has_value() == false )
        {
            SW_LOG_ERROR_ID( "PackCooker.SettingsNotWritable", "Pack cook settings could not be written as JSON: %#", settingsHash.error() );
            return false;
        }
        desc._settingsHash = *settingsHash;

        PackCookerInternal::PackSelection selection;
        if ( PackCookerInternal::selectFiles( config, params, listDomain, plan._gamePackLists, desc, selection ) == false )
            return false;

        uint32                             failedCount = 0;
        PackCookerInternal::PackCookTiming timing;
        const Stopwatch                    totalWatch;
        const int64                        outputHashStart = cookCache.getOutputHashNanoseconds(); // 이 쿠킹의 몫만 센다
        vector<string>                     listWrittenPath;                                        // 이 쿠킹이 쓴 팩(팩 폴더 기준 `<하위 폴더>/<팩>`) — 끝의 팩 폴더 정리가 남길 것
        // 기동 때 마운트하는 청크 — 기본과 이름 붙은 패턴 청크. 씬 청크 · 공유 청크는 도메인 기본 팩의 목록 항목에 적어 씬을 열 때 마운트한다.
        unordered_set<string> uniqueStartupChunk{ string{} };
        for ( const PackChunkRule& rule : config._split._listChunkRule )
        {
            uniqueStartupChunk.insert( rule._name );
        }
        // 모든 도메인의 목록 · 몫을 먼저 정한다. 청크 목록은 기본 팩 안에 담으므로 씬이 닿는 청크를 첫 팩을 굽기 전에 알아야 한다.
        unordered_map<string, string>              mapPlacedChunk; // 담긴 에셋 id → 놓인 청크(기동 필수는 빈 글, 미룬 청크는 `<도메인 줄기>.<청크>`)
        vector<PackCookerInternal::PackDomainPlan> listDomainPlan;
        listDomainPlan.reserve( listDomain.size() );
        for ( const string& domain : listDomain )
        {
            PackCookerInternal::PackDomainPlan& domainPlan = listDomainPlan.emplace_back();
            domainPlan._domain                             = domain;
            const auto itAppID                             = plan._mapDLCAppID.find( domain );
            domainPlan._dlcAppID                           = itAppID != plan._mapDLCAppID.end() ? itAppID->second : 0;
            if ( PackCookerInternal::collectDomainItems( config, params, domain, selection, domainPlan._listing ) == false )
                return false;
            PackCookerInternal::logListingNotes( params, domain, domainPlan._listing );
        }
        // 본편 셰이더의 변형 가운데 DLC 만 쓰는 것은 모든 도메인의 목록을 고른 뒤에야 그 DLC 의 목록으로 옮길 수 있다 — 나누기는 그 뒤다.
        if ( PackCookerInternal::assignDLCShaderVariants( listDomainPlan ) == false )
            return false;
        for ( PackCookerInternal::PackDomainPlan& domainPlan : listDomainPlan )
        {
            if ( PackCookerInternal::planDomain( config, selection, uniqueStartupChunk, domainPlan, mapPlacedChunk ) == false )
                return false;
        }
        PackChunkManifest sceneManifest;
        if ( PackCookerInternal::tryMakeSceneManifest( selection, mapPlacedChunk, sceneManifest ) == false )
            return false;

        unordered_map<string, vector<string>> mapChunkPack; // 미루는 청크(`<도메인 줄기>.<청크>`) → 팩 파일 이름
        for ( const PackCookerInternal::PackDomainPlan& domainPlan : listDomainPlan )
        {
            const string& domain = domainPlan._domain;
            if ( PackCookerInternal::isWrittenDomain( params, domain ) == false )
                continue;
            // 고른 파일 목록의 해시는 도메인마다 한 번 센다(전체 정렬이라 몫마다 세면 몫 수만큼 든다).
            const uint64 selectionHash = PackCookerInternal::computeSelectionHash( desc._settingsHash, domain, selection, domainPlan._variantHash );
            bool         bDomainFailed = false;
            const auto   cookPart      = [&]( size_t partIndex, const vector<PackCookerInternal::PackItem>& listManifestItem, uint64 manifestHash )
            {
                const Part&           part                 = domainPlan._listPart[partIndex];
                const string          packName             = makePackFileName( domain, part._chunk, part._number );
                const bool            bDeferred            = domainPlan._listPartChunkKey[partIndex].empty() == false;
                INetSecurityProvider* pBlockDigestProvider = bDeferred ? params._pDigestProvider : nullptr; // 미루는 청크만 블록 해시 표를 쓴다(기동 필수 팩은 서명 채널도 신뢰 없이 연다)
                const string_view     folderName           = bDeferred ? string_view( PackFolderLayout::kChunkFolder ) : PackFolderLayout::findDomainFolder( domain );
                const AbsolutePath    outputPath           = params._packOutputDir.join( folderName ).join( packName );
                listWrittenPath.push_back( PathUtil::joinPath( folderName, packName ) );
                // 기록은 타깃 · 백엔드마다 따로 둔다 — 같은 팩 이름을 다른 설정으로 번갈아 베이크해도 서로의 기록을 덮지 않는다.
                const string outputID   = makeRecordID( desc._target, params._cookedDir.str(), packName );
                CookJobDesc  partDesc   = desc;
                partDesc._settingsHash  = PackCookerInternal::computePartHash( selectionHash, part, pBlockDigestProvider, manifestHash, domainPlan._dlcAppID );
                const CookResult result = cookCache.cookStreamedFile( partDesc, outputID, packName, outputPath, [&]
                { return PackCookerInternal::cookDomainPack( config, params, selection, domainPlan, outputPath, part, listManifestItem, pBlockDigestProvider, timing ); } );
                if ( result == CookResult::Failed )
                {
                    bDomainFailed = true;
                    ++failedCount;
                }
                else if ( result != CookResult::Skipped )
                {
                    ++outPackCount;
                }
            };

            // 미루는 청크를 먼저 굽는다. 기본 팩에 담는 목록이 그 팩 파일의 크기 · 요약을 든다.
            for ( size_t partIndex = 0; partIndex < domainPlan._listPart.size(); ++partIndex )
            {
                const string& chunkKey = domainPlan._listPartChunkKey[partIndex];
                if ( chunkKey.empty() )
                    continue;
                const Part& part = domainPlan._listPart[partIndex];
                mapChunkPack[chunkKey].push_back( makePackFileName( domain, part._chunk, part._number ) );
                cookPart( partIndex, {}, 0 );
            }
            vector<PackCookerInternal::PackItem> listManifestItem;
            uint64                               manifestHash = 0;
            if ( bDomainFailed )
                continue;
            if ( PackCookerInternal::tryMakeManifestItems( params, domain, sceneManifest, mapChunkPack, listManifestItem, manifestHash ) == false )
            {
                ++failedCount;
                continue;
            }
            for ( size_t partIndex = 0; partIndex < domainPlan._listPart.size(); ++partIndex )
            {
                if ( domainPlan._listPartChunkKey[partIndex].empty() == false )
                    continue;
                const bool bFirstPack = domainPlan._listPart[partIndex].isFirstPack();
                cookPart( partIndex, bFirstPack ? listManifestItem : vector<PackCookerInternal::PackItem>{}, bFirstPack ? manifestHash : 0 );
            }
        }
        // 이번에 쓰지 않은 팩을 팩 폴더에서 지운다 — 지난 쿠킹이 더 잘게 나눈 형제 팩(마운트가 같은 도메인의 겹침으로 거절하거나 지운 항목을 되살린다), 굽지 않게 된 도메인의 팩, 옛 배치의 팩.
        // 실패가 있으면 지우지 않는다. 진 도메인은 기본 팩을 쓴 목록에 올리지 못해 멀쩡한 팩이 옛 팩으로 보인다.
        const PackSweepScope sweepScope = params._onlyDLC.empty() ? PackSweepScope::WholeFolder : PackSweepScope::WrittenDomains;
        if ( failedCount == 0 && removeStalePacks( params._packOutputDir, listWrittenPath, sweepScope ) == false )
            ++failedCount;
        PackCookerInternal::logSummary( outPackCount, failedCount, desc._target, totalWatch.getElapsed().toNanoseconds(),
                                        cookCache.getOutputHashNanoseconds() - outputHashStart, timing );
        return failedCount == 0;
    }
} // namespace sw
