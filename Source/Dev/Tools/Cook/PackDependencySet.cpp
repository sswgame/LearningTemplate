#include "pch.h"

#include "Dev/Tools/Cook/PackDependencySet.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/PathRules.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"

#include "Dev/Engine/Data/Asset/AssetReferenceFields.h"
#include "Dev/Tools/Cook/ShippedRenderLayer.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Data/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/Pack/PackPatchManifest.h"
#include "Engine/Data/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/Rendering/Graphics/Shader/Compile/ShaderSourceResolver.h"
#include "Engine/System/Config/Pack/PackConfig.h"
#include "Engine/System/Config/Pack/PackEngineSettings.h"
#include "Engine/World/Object/Component/DeclarationCatalogSubsystem.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct PackDependencySetInternal
        {
            /** @brief 두 낱말의 열쇠(`<앞>\t<뒤>` — 불린 항목의 이름 공간 · id)입니다. */
            static string makeTabKey( string_view first, string_view second )
            {
                StringBuilder<constant::buffer::kMax256> builder;
                builder.appendFormat( "%#\t%#", first, second );
                return builder.toString();
            }

            /** @brief 항목 하나가 불렸다고 적습니다. 경로 · GUID 참조는 참조 칸이 푼다. */
            static void appendNamedKey( string_view type, string_view id, PackDependencySet::Graph::Text& inoutText )
            {
                const bool bPlainName = id.empty() == false && id.find( '/' ) == string_view::npos;
                if ( bPlainName && AssetIndex::isReferenceText( id ) == false )
                    inoutText._listNamedKey.push_back( makeTabKey( type, id ) );
            }

            /** @brief 값 @p value 를 낱말로 갈라 @p type 의 항목으로 부릅니다. */
            static void appendNamedTokens( string_view type, string_view value, PackDependencySet::Graph::Text& inoutText )
            {
                StringUtil::forEachToken( value, XMLReadUtil::kListSeparators, [&]( string_view token )
                { appendNamedKey( type, token, inoutText ); } );
            }

            /** @brief 열린 카탈로그의 항목 하나입니다(이번 고르기에서 닿은 카탈로그 — 그래프의 항목을 가리킨다). */
            struct OpenEntry
            {
                const PackDependencySet::Graph::File::Entry* _pEntry{ nullptr };
                const PackDependencySet::Graph::File*        _pCatalog{ nullptr };
            };

            /** @brief 한 번의 고르기 상태입니다. 담은 집합과 걸을 차례를 든다 — 글을 읽고 푸는 일은 그래프(`PackDependencySet::Graph`)가 파일마다 한 번만 한다. */
            struct ReachTraversal
            {
                PackDependencySet::Graph&                                    _graph;
                const unordered_set<string>&                                 _uniqueDeferredRoot;
                unordered_set<string>&                                       _uniqueIncluded;
                unordered_set<string>&                                       _uniqueReferencedExcluded;
                vector<string>                                               _listPending;        ///< 담았고 아직 걷지 않은 파일
                unordered_set<string>                                        _uniqueWholeCatalog; ///< 모든 항목이 쓰이는 카탈로그 파일
                unordered_set<string>                                        _uniqueNamedKey;     ///< 불린 항목(`<이름 공간>\t<id>`)
                vector<string>                                               _listPendingKey;     ///< 불렸고 아직 찾아보지 않은 항목
                unordered_set<const PackDependencySet::Graph::File::Entry*>  _uniqueVisitedEntry;
                unordered_map<string, vector<OpenEntry>>                     _mapOpenEntry;   ///< 항목 열쇠 → 열린 카탈로그의 그 항목들(연 순서)
                unordered_map<string, const PackDependencySet::Graph::File*> _mapOpenCatalog; ///< 카탈로그 파일 id → 그 사실(주소는 그래프가 고정한다)
                uint8                                                        _bFailed       : 1;
                uint8                                                        _bBaseGameOnly : 1; ///< DLC 의 뿌리를 쓰지 않는다(`PackDependencySet::collectBaseGame`)

                ReachTraversal( PackDependencySet::Graph& graph, const unordered_set<string>& uniqueDeferredRoot, unordered_set<string>& uniqueIncluded, unordered_set<string>& uniqueReferencedExcluded )
                    : _graph{ graph }
                    , _uniqueDeferredRoot{ uniqueDeferredRoot }
                    , _uniqueIncluded{ uniqueIncluded }
                    , _uniqueReferencedExcluded{ uniqueReferencedExcluded }
                    , _listPending{}
                    , _uniqueWholeCatalog{}
                    , _uniqueNamedKey{}
                    , _listPendingKey{}
                    , _uniqueVisitedEntry{}
                    , _mapOpenEntry{}
                    , _mapOpenCatalog{}
                    , _bFailed{ SW_FALSE }
                    , _bBaseGameOnly{ SW_FALSE }
                {
                }

                /** @brief 뿌리 @p id(에셋 id 나 도메인)를 이 고르기가 쓰지 않으면 true 입니다. */
                bool isSkippedRoot( string_view id ) const { return _bBaseGameOnly == SW_TRUE && AssetPaths::findDLCDomain( id ).empty() == false; }

                /** @brief 글 하나의 참조와 부르는 항목을 따라갑니다. */
                void follow( const PackDependencySet::Graph::Text& text, const string& referrer )
                {
                    for ( const string& key : text._listNamedKey )
                    {
                        if ( _uniqueNamedKey.insert( key ).second )
                            _listPendingKey.push_back( key );
                    }
                    for ( const PackDependencySet::Graph::Text::Reference& reference : text._listReference )
                    {
                        resolve( reference._path, referrer, reference._field, reference._reach );
                    }
                }

                /** @brief 항목 하나를 따라갑니다(한 번만). */
                void visitEntry( const PackDependencySet::Graph::File::Entry& entry, const string& catalogID )
                {
                    if ( _uniqueVisitedEntry.insert( &entry ).second )
                        follow( entry._text, catalogID );
                }

                /** @brief 닿은 카탈로그를 엽니다. 항목 밖의 글은 늘 따라가고, 이미 불린 항목 · 통째로 쓰는 파일의 항목을 따라간다. */
                void openCatalog( const PackDependencySet::Graph::File& file )
                {
                    _mapOpenCatalog[file._assetID] = &file;
                    follow( file._text, file._assetID );
                    const bool bWhole = ContainerUtil::contains( _uniqueWholeCatalog, file._assetID );
                    for ( const PackDependencySet::Graph::File::Entry& entry : file._listEntry )
                    {
                        if ( bWhole || ContainerUtil::contains( _uniqueNamedKey, entry._key ) )
                            visitEntry( entry, file._assetID );
                    }
                    for ( const PackDependencySet::Graph::File::Entry& entry : file._listEntry )
                    {
                        _mapOpenEntry[entry._key].push_back( OpenEntry{ &entry, &file } );
                    }
                }

                /** @brief 불린 항목을 열린 카탈로그에서 찾아 따라갑니다. 아직 열지 않은 파일은 열 때 `_uniqueNamedKey` 로 본다. 없는 id 는 담을 것이 없다. */
                void visitNamedKey( const string& key )
                {
                    const auto entryIter = _mapOpenEntry.find( key );
                    if ( entryIter == _mapOpenEntry.end() )
                        return;
                    const vector<OpenEntry> listOpen = entryIter->second; // 따라가는 동안 새 카탈로그가 열려 색인이 자랄 수 있다 — 지금 연 것까지만 본다
                    for ( const OpenEntry& open : listOpen )
                    {
                        visitEntry( *open._pEntry, open._pCatalog->_assetID );
                    }
                }

                /** @brief 통째로 쓰게 된 카탈로그를 표시합니다. 이미 열었으면 모든 항목을 따라간다. */
                void markWholeCatalog( const string& assetID )
                {
                    if ( _uniqueWholeCatalog.insert( assetID ).second == false )
                        return;
                    const auto catalogIter = _mapOpenCatalog.find( assetID );
                    if ( catalogIter == _mapOpenCatalog.end() )
                        return;
                    const PackDependencySet::Graph::File& file = *catalogIter->second;
                    for ( const PackDependencySet::Graph::File::Entry& entry : file._listEntry )
                    {
                        visitEntry( entry, assetID );
                    }
                }

                /** @brief 담을 수 있는 파일 하나를 담습니다. 처음 담으면 걸을 차례에 넣는다. */
                void include( const string& assetID, PackCatalogDependency reach )
                {
                    if ( reach == PackCatalogDependency::Whole && _graph.findCatalogRule( assetID ) != nullptr )
                        markWholeCatalog( assetID );
                    if ( _uniqueIncluded.insert( assetID ).second )
                        _listPending.push_back( assetID );
                }

                /**
                 * @brief 참조 하나(@p path — 정규화)를 풉니다. 담을 파일이면 담고, 폴더면 그 아래 전부를 담고, 제외 규칙이 뺀 원본이면 넘어간다. 아무것도 아니면 오류다.
                 * @param referrer 가리킨 쪽(오류 문구용 — 파일 id 와 칸)
                 * @param reach 이 참조가 카탈로그 파일에 닿으면 그 파일을 어떻게 쓰는가
                 */
                void resolve( const string& path, string_view referrer, string_view field, PackCatalogDependency reach )
                {
                    if ( ContainerUtil::contains( _graph.getFiles()._uniquePackable, path ) )
                    {
                        include( path, reach );
                        return;
                    }
                    // 제외 규칙이 뺀 원본(백엔드 쿠킹본이 스테이징에 있는 셰이더 원본, 생성 머티리얼이 담기는 머티리얼 그래프 원본)은 빠진 것이 아니다.
                    if ( ContainerUtil::contains( _graph.getFiles()._uniqueExisting, path ) )
                    {
                        _uniqueReferencedExcluded.insert( path );
                        return;
                    }
                    const vector<string>* const pListUnder = _graph.findPackableUnder( path );
                    if ( pListUnder != nullptr )
                    {
                        // 폴더를 가리키는 참조는 런타임이 그 폴더를 훑는다는 뜻이다(외형 데이터 폴더 · 시나리오 사본 원본) — 그 아래 전부가 쓰인다.
                        for ( const string& assetID : *pListUnder )
                        {
                            include( assetID, reach );
                        }
                        return;
                    }
                    if ( _graph.isExistingFolder( path ) )
                        return;
                    SW_LOG_ERROR_ID( "PackReachability.MissingReference", "Pack cook: %# (%#) references '%#', which is not in any cooked domain - fix the reference or add the asset (nothing is dropped silently)",
                                     referrer, field, path );
                    _bFailed = SW_TRUE;
                }

                /** @brief @p matched(에셋 id)가 이 구성에서 쓰는 항상 담기 묶음 하나에 맞으면 true 입니다. DLC 의 파일은 같은 상대 경로의 게임 규칙을 따른다(`PackDependencySet::Graph::makeRuleMatchID`). */
                bool matchesAlwaysCook( const string& matched ) const
                {
                    const string patternID = PackDependencySet::Graph::makeRuleMatchID( matched );
                    for ( const PackAlwaysCookRule& rule : _graph.getRules()._listAlwaysCook )
                    {
                        if ( rule._bAutomationOnly && _graph.getFiles()._bIncludeAutomation == false )
                            continue; // 자동화 없는 배포 - 시나리오는 읽히지 않는다
                        if ( rule._scope.isApplicableTo( matched ) == false )
                            continue; // 이 팩에는 닿지 않는 규칙이다(다른 게임의 규칙 · 이 게임이 덮은 엔진 규칙)
                        if ( StringUtil::matchesAnyPathPattern( rule._listPattern, patternID ) && StringUtil::matchesAnyPathPattern( rule._listExcludePattern, patternID ) == false )
                            return true;
                    }
                    return false;
                }

                /** @brief @p assetID 가 자동화 전용 묶음의 파일인데 이 구성에 실행기가 없으면 true 입니다 — 매니페스트가 적은 자동화 데이터(벤치 설정)를 배포 팩에 끌고 가지 않는다. */
                bool isExcludedAutomationFile( const string& assetID ) const
                {
                    if ( _graph.getFiles()._bIncludeAutomation )
                        return false;
                    for ( const PackAlwaysCookRule& rule : _graph.getRules()._listAlwaysCook )
                    {
                        const bool bAutomationRule = rule._bAutomationOnly && rule._scope.isApplicableTo( assetID );
                        if ( bAutomationRule && StringUtil::matchesAnyPathPattern( rule._listPattern, assetID ) )
                            return true;
                    }
                    return false;
                }

                /** @brief 항상 담기 묶음에 맞는 파일을 뿌리로 담습니다(제외 규칙이 뺀 원본이면 그 쿠킹본만 담도록 적는다). 뿌리 수를 돌려준다. */
                uint32 addAlwaysCookRoots()
                {
                    uint32 rootCount = 0;
                    for ( const string& assetID : _graph.getFiles()._uniqueExisting )
                    {
                        const bool bHeldBack = ContainerUtil::contains( _uniqueDeferredRoot, assetID ) || isSkippedRoot( assetID );
                        if ( bHeldBack || matchesAlwaysCook( assetID ) == false )
                            continue;
                        ++rootCount;
                        if ( ContainerUtil::contains( _graph.getFiles()._uniquePackable, assetID ) )
                            include( assetID, PackCatalogDependency::Whole );
                        else
                            _uniqueReferencedExcluded.insert( assetID );
                    }
                    return rootCount;
                }

                /** @brief 코드가 상수로 읽는 에셋을 뿌리로 담습니다. 뿌리 수를 돌려준다. */
                uint32 addCodeRoots()
                {
                    for ( const string& root : _graph.getFiles()._listCodeRoot )
                    {
                        resolve( PathUtil::normalizePath( root ).str(), "SW_ASSET_COOK_ROOT", root, PackCatalogDependency::Whole );
                    }
                    return static_cast<uint32>( _graph.getFiles()._listCodeRoot.size() );
                }

                /** @brief 배포 엔진 설정 층이 읽는 에셋(`PackDependencySet::Graph::Files::_listConfigRoot`)을 뿌리로 담습니다. 뿌리 수를 돌려준다. */
                uint32 addConfigRoots()
                {
                    for ( const string& root : _graph.getFiles()._listConfigRoot )
                    {
                        resolve( PathUtil::normalizePath( root ).str(), "EngineConfig", "_listRenderPipeline", PackCatalogDependency::Whole );
                    }
                    return static_cast<uint32>( _graph.getFiles()._listConfigRoot.size() );
                }

                /**
                 * @brief 도메인 뿌리의 리다이렉트 표(`AssetRedirect::makeTableID` 자리의 `redirects.xml`)를 담습니다. 뿌리 수를 돌려준다.
                 * @details 팩 색인이 정체성 대체 줄을 담는 자리라(`AssetRedirect::parseIdentityRows`) 참조 칸으로는 닿지 않는다 — 빠지면 배포 팩에서 지운 에셋의 GUID 를 적은 세이브가 풀리지 않는다.
                 *          훑지 않는다: `from` 은 이제 없는 에셋이라 따라가면 빠진 참조다(참조 검사도 표를 보지 않는다 — `AssetReferenceFields::isReferrer`).
                 *          언리얼은 리다이렉터가 패키지(`UObjectRedirector`)라 그 경로를 참조하는 쪽이 쿠킹에 끌고 오고, 여기는 도메인마다 표 하나라 뿌리로 둔다.
                 */
                uint32 addRedirectTableRoots()
                {
                    uint32 rootCount = 0;
                    // 디스크에 있는 도메인 표를 본다 — 담을 수 있는 집합만 보면 제외 규칙(`PackConfig.json`)이 뺀 표가 조용히 빠지고, 색인은 "표가 없는 도메인" 을
                    // 정상으로 본다(설계 2026-11-17 X1). 그 표는 쿠킹 오류다.
                    for ( const string& assetID : _graph.getFiles()._uniqueExisting )
                    {
                        const bool bDomainTable = AssetRedirect::isTable( assetID ) && AssetRedirect::makeTableID( assetID ) == assetID;
                        if ( bDomainTable == false || isSkippedRoot( assetID ) )
                            continue;
                        if ( ContainerUtil::contains( _graph.getFiles()._uniquePackable, assetID ) == false )
                        {
                            SW_LOG_ERROR_ID( "PackCooker.RedirectTableExcluded", "Pack cook: the redirect table '%#' is excluded by the pack rules - replaced GUIDs would not resolve at runtime (keep it in the pack)",
                                             assetID );
                            _bFailed = SW_TRUE;
                            continue;
                        }
                        _uniqueIncluded.insert( assetID );
                        ++rootCount;
                    }
                    return rootCount;
                }

                /**
                 * @brief 굽는 도메인마다 태그 · 플래그 선언 표를 담습니다. 뿌리 수를 돌려준다.
                 * @details 기동 단계(`DeclarationCatalogSubsystem`)가 마운트된 팩에서 이름으로 읽고 아무 참조도 표를 가리키지 않는다. 빠지면 배포본이 그 팩의 태그를 몰라 데이터 로드가 멈춘다.
                 *          언리얼 쿠커가 플러그인의 `Config/Tags/<이름>.ini` 를 늘 싣는 자리다. 엔진 팩의 필수 표가 없거나, 있는 표를 제외 규칙이 빼면 쿠킹 오류다.
                 */
                uint32 addDeclarationTableRoots()
                {
                    uint32 rootCount = 0;
                    for ( const string& domain : _graph.getFiles()._listDomain )
                    {
                        if ( isSkippedRoot( domain ) )
                            continue;
                        const bool                          bEngine  = domain == constant::path::kEnginePack;
                        const optional<ContentPackManifest> manifest = loadManifest( domain, bEngine ? Requirement::Required : Requirement::Optional );
                        if ( manifest.has_value() == false )
                            continue;
                        vector<pair<string, string>> listEntry; // (종류, 에셋 id)
                        for ( const ContentPackEntry& entry : manifest->getEntries() )
                        {
                            string entryID = makeEntryID( domain, entry ); // 풀리지 않는 줄은 종류를 몰라 표일 수 있다 — 여기서 쿠킹 오류다
                            if ( entryID.empty() == false )
                                listEntry.emplace_back( ContentPackManifest::makeEntryType( entry, entryID ), std::move( entryID ) );
                        }
                        for ( const DeclarationCatalogSubsystem::File& file : DeclarationCatalogSubsystem::kArrTableFile )
                        {
                            bool bListed = false;
                            for ( const auto& [entryType, tableID] : listEntry )
                            {
                                if ( entryType != file._pType )
                                    continue;
                                bListed = true;
                                if ( ContainerUtil::contains( _graph.getFiles()._uniquePackable, tableID ) == false )
                                {
                                    SW_LOG_ERROR_ID( "PackReachability.DeclarationTableExcluded", "Pack cook: the declaration table '%#' is excluded by the pack rules - a shipped build would not know its names (keep it in the pack)",
                                                     tableID );
                                    _bFailed = SW_TRUE;
                                    continue;
                                }
                                include( tableID, PackCatalogDependency::Whole );
                                ++rootCount;
                            }
                            const bool bRequired = file._bRequiredInEnginePack && bEngine;
                            if ( bRequired && bListed == false )
                            {
                                SW_LOG_ERROR_ID( "PackReachability.DeclarationTableMissing", "Pack cook: the engine pack manifest does not list its '%#' table - a shipped build stops at startup", file._pType );
                                _bFailed = SW_TRUE;
                            }
                        }
                    }
                    return rootCount;
                }

                /**
                 * @brief 굽는 게임들의 덮어쓰기 층 뿌리 폴더 아래 전부를 뿌리로 담습니다. 뿌리 수를 돌려준다.
                 * @details 층 파일은 참조로 닿지 않아(런타임이 원본을 읽을 때 찾는다) 따로 담지 않으면 개발 실행에서만 얹히고 배포 팩에서는 조용히 빠진다.
                 *          언리얼은 참조 없이 읽는 폴더를 `DirectoriesToAlwaysCook` 에 따로 적는다. 여기는 층을 선언한 게임 설정이 그 목록이라 두 곳에 적지 않는다.
                 */
                uint32 addLayerRoots()
                {
                    uint32 rootCount = 0;
                    for ( const vector<string>& listRoot : _graph.getFiles()._listGameLayerRoot )
                    {
                        for ( const string& root : listRoot )
                        {
                            if ( isSkippedRoot( root ) )
                                continue;
                            resolve( root, "_listAssetLayer", root, PackCatalogDependency::Whole );
                            ++rootCount;
                        }
                    }
                    return rootCount;
                }

                /** @brief 팩 @p packRoot 의 매니페스트 에셋 id 입니다(쿠킹 입력의 정규화한 id). */
                static string makeManifestID( string_view packRoot ) { return PathUtil::normalizePath( ContentPackManifest::makeAssetID( packRoot ) ).str(); }

                /** @brief 팩 @p packRoot 의 매니페스트를 쿠킹 입력에서 읽기만 합니다(담지 않는다). 팩 목록(`ContentPackList::loadWith`)이 쓴다. */
                expected<ContentPackManifest> readManifest( string_view packRoot ) const
                {
                    const string manifestID = makeManifestID( packRoot );
                    string       text;
                    if ( _graph.getSource().readText( manifestID, text ) == false )
                        return unexpected( Error{ Error::Type::NotFound, "the pack has no readable manifest - its data cannot be found", manifestID } );
                    return ContentPackManifest::parseText( text, manifestID );
                }

                /** @brief 매니페스트 @p manifestID 를 담습니다. 담는 규칙이 빼면 오류를 남기고 false 다(배포본이 그 팩의 데이터를 찾지 못한다). */
                bool includeManifest( const string& manifestID )
                {
                    if ( ContainerUtil::contains( _graph.getFiles()._uniquePackable, manifestID ) == false )
                    {
                        SW_LOG_ERROR_ID( "PackReachability.ManifestExcluded", "Pack cook: the pack manifest '%#' is excluded by the pack rules - a shipped build could not find its data (keep it in the pack)", manifestID );
                        _bFailed = SW_TRUE;
                        return false;
                    }
                    include( manifestID, PackCatalogDependency::Whole );
                    return true;
                }

                /** @brief 팩 @p packRoot 의 매니페스트를 쿠킹 입력에서 읽어 담습니다. 틀렸거나, 꼭 있어야 하는데 없으면 오류를 남기고 없음이다. */
                optional<ContentPackManifest> loadManifest( string_view packRoot, Requirement need = Requirement::Required )
                {
                    const string manifestID = makeManifestID( packRoot );
                    if ( need == Requirement::Optional && ContainerUtil::contains( _graph.getFiles()._uniqueExisting, manifestID ) == false )
                        return nullopt;
                    expected<ContentPackManifest> manifest = readManifest( packRoot );
                    if ( manifest.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "PackReachability.ManifestInvalid", "Pack cook: pack %# - %#", packRoot, manifest.error() );
                        _bFailed = SW_TRUE;
                        return nullopt;
                    }
                    if ( includeManifest( manifestID ) == false )
                        return nullopt;
                    return std::move( *manifest );
                }

                /**
                 * @brief 팩 @p packRoot 가 싣는 팩 목록(`ContentPackList`, 런타임 `ContentPackManifest::resolveType` 와 같은 규칙)을 쿠킹 입력에서 읽습니다. 못 읽으면 오류를 남기고 없음이다.
                 * @details 매니페스트는 여기서 담지 않는다 — 자동화 전용 팩(`automationOnly`)은 자동화를 담지 않는 쿠킹에서 도메인부터 빠져 담을 수 없다. 담는 쪽이 팩마다 `includeManifest` 로 고른다.
                 *          부르는 쪽이 없음을 받으면 실패로 둔다(`_bFailed`).
                 */
                optional<ContentPackList> loadPackList( string_view packRoot ) const
                {
                    // DLC 는 게임 팩의 목록에만 붙는다 — 공용 팩의 목록(`<RequiredData pack>`)에는 없다(`ContentPackList::load` 와 같은 규칙).
                    const bool                bGame           = VectorUtil::contains( _graph.getFiles()._listGameDomain, string{ packRoot } );
                    const vector<string>      listDLCPackRoot = bGame ? ContentPackList::selectDLCPackRoots( _graph.getFiles()._listDomain ) : vector<string>{};
                    expected<ContentPackList> list            = ContentPackList::loadWith( packRoot, listDLCPackRoot, [this]( string_view listedRoot )
                    { return readManifest( listedRoot ); } );
                    if ( list.has_value() )
                        return std::move( *list );
                    SW_LOG_ERROR_ID( "PackReachability.PackListUnreadable", "Pack cook: the packs of %# could not be listed - %#", packRoot, list.error() );
                    return nullopt;
                }

                /** @brief 목록의 팩 @p pack 이 이 쿠킹이 담는 팩이면 true 입니다. 자동화 전용 팩은 자동화를 담는 쿠킹(`_bIncludeAutomation`)만 담는다. */
                bool isCookedPack( const ContentPackList::Entry& pack ) const { return pack._manifest.isAutomationOnly() == false || _graph.getFiles()._bIncludeAutomation; }

                /** @brief 에셋 @p guid 의 id 를 쿠킹 입력(`PackDependencySet::Graph::ISource::tryGetAssetID`)에서 풉니다. */
                optional<string> resolveAsset( const AssetGUID& guid ) const
                {
                    string assetID;
                    return _graph.getSource().tryGetAssetID( guid, assetID ) ? optional<string>{ std::move( assetID ) } : nullopt;
                }

                /** @brief 목록 @p packs 에서 팩 공용 종류 @p type 의 줄을 고릅니다. 줄의 종류는 쿠킹 입력이 푼 에셋의 접미사다. */
                expected<ContentPackList::TypeMatch> findSharedType( const ContentPackList& packs, string_view type ) const
                {
                    return packs.findType( type, {}, SW_DELEGATE_METHOD( ContentPackList::ResolveAssetDelegate, &ReachTraversal::resolveAsset, this ) );
                }

                /** @brief 매니페스트 줄 @p entry 의 에셋 id 입니다. 못 풀면 오류를 남기고 빈 글이다. */
                string makeEntryID( string_view packRoot, const ContentPackEntry& entry )
                {
                    expected<string> assetID = ContentPackManifest::makeEntryID( packRoot, entry, entry._guid.has_value() ? resolveAsset( *entry._guid ) : optional<string>{} );
                    if ( assetID.has_value() )
                        return PathUtil::normalizePath( PathRules::trimTrailingSlashes( *assetID ) ).str();
                    SW_LOG_ERROR_ID( "PackReachability.ManifestEntryUnresolved", "Pack cook: %# - %#", ContentPackManifest::makeAssetID( packRoot ), assetID.error() );
                    _bFailed = SW_TRUE;
                    return {};
                }

                /**
                 * @brief 굽는 게임마다 그 게임이 싣는 팩(`ContentPackList`)의 매니페스트 줄(카탈로그 · 미니게임 · 게임 설정)을 뿌리로 담고, 게임 설정의 `<RequiredData type pack>` 이 가리키는 팩의 줄을 담습니다. 뿌리 수를 돌려준다.
                 * @details 런타임이 같은 목록으로 찾으므로(`GamePackDataUtil`) 목록의 매니페스트에 적은 것이 곧 런타임이 이름 없이 읽는 것이다.
                 *          공용 팩(`ContentPackList::isSharedPack`)은 게임과 상관없이 늘 굽는 팩이라 그 줄은 여기서 담지 않는다. 선언 표는 `addDeclarationTableRoots`, 데이터는 `<RequiredData>` 가 통째로 담는다.
                 *          그래서 게임이 읽는 공용 팩 종류(게임 기능이 거는 카탈로그 포함)는 게임 설정의 `<RequiredData>` 에 적는다.
                 *          자동화 전용 팩은 자동화를 담는 쿠킹만 담는다(`isCookedPack`).
                 */
                uint32 addRequiredDataRoots()
                {
                    uint32 rootCount = 0;
                    for ( const string& gameDomain : _graph.getFiles()._listGameDomain )
                    {
                        const optional<ContentPackList> packs = loadPackList( gameDomain );
                        if ( packs.has_value() == false )
                        {
                            _bFailed = SW_TRUE;
                            continue;
                        }
                        for ( const ContentPackList::Entry& pack : packs->getPacks() )
                        {
                            if ( isSkippedRoot( pack._packRoot ) )
                                continue;
                            const bool bPackIncluded = ContentPackList::isSharedPack( pack._packRoot ) == false && isCookedPack( pack ) && includeManifest( makeManifestID( pack._packRoot ) );
                            if ( bPackIncluded == false )
                                continue;
                            for ( const ContentPackEntry& entry : pack._manifest.getEntries() )
                            {
                                const string entryID = makeEntryID( pack._packRoot, entry );
                                if ( entryID.empty() || isExcludedAutomationFile( entryID ) )
                                    continue;
                                resolve( entryID, ContentPackManifest::makeAssetID( pack._packRoot ), ContentPackManifest::makeEntryType( entry, entryID ), PackCatalogDependency::Whole );
                                ++rootCount;
                            }
                        }
                        const expected<ContentPackList::TypeMatch> settingsEntry = findSharedType( *packs, constant::path::kGameSettingsType );
                        if ( settingsEntry.has_value() == false )
                        {
                            SW_LOG_ERROR_ID( "PackReachability.GameSettingsMissing", "Pack cook: game pack %# has no game settings - %#", gameDomain, settingsEntry.error() );
                            _bFailed = SW_TRUE;
                            continue;
                        }
                        const string settingsID = makeEntryID( *settingsEntry->_pPackRoot, *settingsEntry->_pEntry );
                        if ( settingsID.empty() )
                            continue;
                        string text;
                        if ( _graph.getSource().readText( settingsID, text ) == false )
                        {
                            SW_LOG_ERROR_ID( "PackReachability.GameSettingsUnreadable", "Pack cook: game settings '%#' could not be read", settingsID );
                            _bFailed = SW_TRUE;
                            continue;
                        }
                        XMLDocument document;
                        if ( document.parse( text, settingsID ) == false )
                        {
                            SW_LOG_ERROR_ID( "PackReachability.GameSettingsInvalid", "Pack cook: game settings '%#' is not valid XML - %#", settingsID, document.getLastError() );
                            _bFailed = SW_TRUE;
                            continue;
                        }
                        // 런타임(`GameSettings::readRequiredData`)과 같은 형식으로 읽는다 — 요소 · 속성 이름은 `RequiredDataParams` 한 곳에 있다.
                        ValidationContext context( settingsID );
                        for ( const XMLNode line : document.getRoot().children( RequiredDataParams::kElementName ) )
                        {
                            const auto [requiredData, bRead] = XMLFields::readProperties<RequiredDataParams>( line, context );
                            if ( bRead )
                                rootCount += addRequiredData( *packs, settingsID, requiredData._type, requiredData._pack );
                            else
                                _bFailed = SW_TRUE;
                        }
                        (void)context.report();
                    }
                    return rootCount;
                }

                /** @brief 필수 데이터 한 줄을 팩 @p pack 이 싣는 팩 목록으로 풉니다(런타임 `GamePack::makeRequiredDataPath` 와 같다). 그 팩이 게임의 팩 목록 @p gamePacks 에 없거나 종류를 적지 않았으면 오류다. */
                uint32 addRequiredData( const ContentPackList& gamePacks, const string& settingsID, string_view type, string_view pack )
                {
                    if ( type.empty() || pack.empty() )
                    {
                        SW_LOG_ERROR_ID( "PackReachability.RequiredDataNeedsBoth", "Pack cook: %#: <RequiredData> needs both type and pack (type='%#' pack='%#')", settingsID, type, pack );
                        _bFailed = SW_TRUE;
                        return 0;
                    }
                    if ( gamePacks.contains( pack ) == false )
                    {
                        SW_LOG_ERROR_ID( "PackReachability.RequiredDataPackNotDependency", "Pack cook: %#: <RequiredData pack=\"%#\"> is not in the game's pack list (game pack and its <Depends>)", settingsID, pack );
                        _bFailed = SW_TRUE;
                        return 0;
                    }
                    const optional<ContentPackList> packs = loadPackList( pack );
                    if ( packs.has_value() == false )
                    {
                        _bFailed = SW_TRUE;
                        return 0;
                    }
                    const expected<ContentPackList::TypeMatch> entry = findSharedType( *packs, type );
                    if ( entry.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "PackReachability.RequiredDataTypeUnknown", "Pack cook: %#: <RequiredData type=\"%#\"> - %#", settingsID, type, entry.error() );
                        _bFailed = SW_TRUE;
                        return 0;
                    }
                    if ( includeManifest( makeManifestID( *entry->_pPackRoot ) ) == false )
                        return 0;
                    const string path = makeEntryID( *entry->_pPackRoot, *entry->_pEntry );
                    if ( path.empty() )
                        return 0;
                    // 런타임은 필수 데이터를 통째로 읽고 모든 항목의 GUID 를 푼다(하나라도 못 풀면 게임이 뜨지 않는다). 그래서 모든 항목이 가리키는 에셋을 담는다(언리얼 DataTable 의 하드 참조 쿠킹).
                    resolve( path, settingsID, RequiredDataParams::kElementName, PackCatalogDependency::Whole );
                    return 1;
                }

                /** @brief 담은 파일 하나의 곁 파일과 참조를 따라갑니다. */
                void visit( const string& assetID )
                {
                    const PackDependencySet::Graph::File& file = _graph.loadFile( assetID );
                    if ( file._bFailed == SW_TRUE )
                        _bFailed = SW_TRUE;
                    for ( const string& companion : file._listCompanion )
                    {
                        include( companion, PackCatalogDependency::Whole );
                    }
                    if ( file._bEntryCatalog == SW_TRUE )
                        openCatalog( file );
                    else
                        follow( file._text, assetID );
                }

                /** @brief 쿠킹의 뿌리 전부를 담고 끝까지 따라갑니다. 뿌리 수를 돌려준다. */
                uint32 runFromCookRoots()
                {
                    uint32 rootCount = addCodeRoots();
                    rootCount += addConfigRoots();
                    rootCount += addAlwaysCookRoots();
                    rootCount += addRequiredDataRoots();
                    rootCount += addRedirectTableRoots();
                    rootCount += addDeclarationTableRoots();
                    rootCount += addLayerRoots();
                    run();
                    return rootCount;
                }

                void run()
                {
                    while ( _listPending.empty() == false || _listPendingKey.empty() == false )
                    {
                        if ( _listPending.empty() == false )
                        {
                            const string assetID = std::move( _listPending.back() );
                            _listPending.pop_back();
                            visit( assetID );
                            continue;
                        }
                        const string key = std::move( _listPendingKey.back() );
                        _listPendingKey.pop_back();
                        visitNamedKey( key );
                    }
                }
            };
        };
    } // namespace

    // ------------------------------------------------------------------------------
    // PackDependencySet::Graph::Files
    // ------------------------------------------------------------------------------
    bool PackDependencySet::Graph::Files::collectConfigRoots()
    {
        // 모든 플랫폼 층을 담는다. 셰이더 쿠킹(`ShaderCookRequestCollector`)도 같은 합집합으로 굽는다.
        vector<ShippedRenderLayer> listLayer;
        if ( ShippedRenderLayer::collect( listLayer ) == false )
            return false;
        ShippedRenderLayer::collectPipelinePaths( listLayer, _listConfigRoot );
        return true;
    }

    // ------------------------------------------------------------------------------
    // PackDependencySet::Graph
    // ------------------------------------------------------------------------------
    PackDependencySet::Graph::Graph( const AssetReferenceFields& params, const DataCatalogReferenceRules& catalogKeys, const PackCookRules& rules, const Files& files,
                                     const ISource& source )
        : _params{ params }
        , _catalogKeys{ catalogKeys }
        , _rules{ rules }
        , _files{ files }
        , _source{ source }
        , _uniqueUnfollowedField{}
        , _mapIDFieldType{}
        , _mapTagType{}
        , _mapPackableUnder{}
        , _uniqueExistingFolder{}
        , _mapFile{}
    {
        // 파일마다 조상 폴더(`a/b/c.x` → `a/b` · `a`)를 한 번 색인한다 — 폴더 참조마다 파일 목록 전체를 훑지 않는다.
        for ( const string& assetID : files._uniquePackable )
        {
            PathRules::forEachAncestorFolder( assetID, [this, &assetID]( string_view folder )
            { _mapPackableUnder[string( folder )].push_back( assetID ); } );
        }
        for ( const string& assetID : files._uniqueExisting )
        {
            PathRules::forEachAncestorFolder( assetID, [this]( string_view folder )
            { _uniqueExistingFolder.insert( string( folder ) ); } );
        }
        for ( const string& field : rules._listUnfollowedProperty )
        {
            _uniqueUnfollowedField.insert( field );
        }
        for ( const PackEntryIDField& idField : rules._listEntryIDProperty )
        {
            _mapIDFieldType[idField._field].push_back( &idField );
        }
        for ( const PackEntryCatalog& catalog : rules._listEntryCatalog )
        {
            if ( catalog._catalogKeyTag.empty() == false )
                _mapTagType.try_emplace( catalog._catalogKeyTag, &catalog._type );
        }
    }

    PackDependencySet::Graph::~Graph() = default;

    const PackDependencySet::Graph::File& PackDependencySet::Graph::loadFile( const string& assetID )
    {
        const auto [fileIter, bInserted] = _mapFile.try_emplace( assetID, nullptr );
        if ( bInserted )
        {
            fileIter->second           = make_unique<File>();
            fileIter->second->_assetID = assetID;
            loadFile( assetID, *fileIter->second );
        }
        return *fileIter->second;
    }

    const vector<string>* PackDependencySet::Graph::findPackableUnder( const string& path ) const
    {
        const auto underIter = _mapPackableUnder.find( path );
        return underIter != _mapPackableUnder.end() ? &underIter->second : nullptr;
    }

    const PackEntryCatalog* PackDependencySet::Graph::findCatalogRule( string_view assetID ) const
    {
        for ( const PackEntryCatalog& rule : _rules._listEntryCatalog )
        {
            if ( StringUtil::endsWith( assetID, rule._suffix ) )
                return &rule;
        }
        return nullptr;
    }

    const string* PackDependencySet::Graph::findIDFieldType( string_view fieldName, string_view assetID ) const
    {
        const auto itField = ContainerUtil::find( _mapIDFieldType, fieldName );
        if ( itField == _mapIDFieldType.end() )
            return nullptr;
        for ( const PackEntryIDField* pField : itField->second )
        {
            if ( pField->_scope.isApplicableTo( assetID ) )
                return &pField->_type;
        }
        return nullptr;
    }

    void PackDependencySet::Graph::collectNamedEntries( XMLNode node, const string& assetID, Text& inoutText ) const
    {
        using Internal = PackDependencySetInternal;
        for ( XMLNode::Attribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            const string* pType = findIDFieldType( attribute.getName(), assetID );
            if ( pType != nullptr )
                Internal::appendNamedTokens( *pType, attribute.getValue(), inoutText );
        }
        for ( const XMLNode child : node.children() )
        {
            const string* pType = findIDFieldType( child.getName(), assetID );
            if ( pType != nullptr )
            {
                Internal::appendNamedTokens( *pType, child.getText(), inoutText );
                for ( const XMLNode item : child.children( kXMLItemTag ) )
                {
                    Internal::appendNamedTokens( *pType, item.getText(), inoutText );
                }
            }
            collectNamedEntries( child, assetID, inoutText );
        }
    }

    void PackDependencySet::Graph::appendKeyUse( const DataCatalogKeyUse& use, Text& inoutText ) const
    {
        const auto itType = ContainerUtil::find( _mapTagType, use._pField->_tag );
        if ( itType != _mapTagType.end() )
            PackDependencySetInternal::appendNamedTokens( *itType->second, use._id, inoutText );
    }

    void PackDependencySet::Graph::collectReferences( string_view text, const string& assetID, Text& inoutText ) const
    {
        vector<AssetReferenceFields::Reference> listReference;
        _params.extract( text, AssetReferenceFields::getSyntaxOf( assetID ), listReference );
        for ( AssetReferenceFields::Reference& reference : listReference )
        {
            if ( ContainerUtil::contains( _uniqueUnfollowedField, reference._field ) || _params.isChecked( reference._path ) == false )
                continue;
            const size_t after  = reference._offset + reference._length;
            const bool   bEntry = after < text.size() && text[after] == '#';
            if ( bEntry )
            {
                const PackEntryCatalog* pRule = findCatalogRule( reference._path );
                if ( pRule != nullptr )
                {
                    const string_view rest = text.substr( after + 1 );
                    PackDependencySetInternal::appendNamedKey( pRule->_type, rest.substr( 0, MathUtil::min( rest.find_first_of( ",; \t\r\n\"'<" ), rest.size() ) ), inoutText );
                }
            }
            inoutText._listReference.push_back( Text::Reference{ std::move( reference._path ), std::move( reference._field ), bEntry ? PackCatalogDependency::Named : PackCatalogDependency::Whole } );
        }
    }

    void PackDependencySet::Graph::loadFile( const string& assetID, File& outFile )
    {
        vector<string> listCompanion;
        AssetCompanionRule::appendCompanionPaths( assetID, listCompanion );
        for ( const string& companion : listCompanion )
        {
            string normalized = PathUtil::normalizePath( companion ).str();
            if ( ContainerUtil::contains( _files._uniquePackable, normalized ) )
                outFile._listCompanion.push_back( std::move( normalized ) ); // 곁 파일은 선택 파일이다 — 없으면 넘어간다
        }
        if ( _params.isTextAsset( assetID ) == false )
            return;
        string text;
        if ( _source.readText( assetID, text ) == false )
        {
            SW_LOG_ERROR_ID( "PackReachability.TextUnreadable", "Pack cook: '%#' could not be read to follow its references", assetID );
            outFile._bFailed = SW_TRUE;
            return;
        }
        const PackEntryCatalog* pRule = findCatalogRule( assetID );
        if ( pRule != nullptr )
        {
            readCatalog( *pRule, assetID, text, outFile );
            return;
        }
        collectReferences( text, assetID, outFile._text );
        const bool bNoTypeTables = _mapIDFieldType.empty() && _mapTagType.empty();
        if ( bNoTypeTables || AssetReferenceFields::getSyntaxOf( assetID ) != AssetReferenceSyntax::XML )
            return;
        XMLDocument document;
        // 깨진 글은 런타임도 읽지 못한다 - 경로 칸은 위에서 이미 모았고, 이 글이 부르는 항목은 없다.
        if ( document.parse( text, assetID ) == false )
            return;
        collectNamedEntries( document.getRoot(), assetID, outFile._text );
        vector<DataCatalogKeyUse> listUse;
        _catalogKeys.collectKeyUses( document.getRoot(), listUse );
        for ( const DataCatalogKeyUse& use : listUse )
        {
            appendKeyUse( use, outFile._text );
        }
    }

    void PackDependencySet::Graph::readCatalog( const PackEntryCatalog& rule, const string& assetID, const string& text, File& outFile )
    {
        using Internal         = PackDependencySetInternal;
        outFile._bEntryCatalog = SW_TRUE;
        XMLDocument document;
        if ( document.parse( text, assetID ) == false )
        {
            SW_LOG_ERROR_ID( "PackReachability.CatalogInvalid", "Pack cook: entry catalog '%#' is not valid XML - %#", assetID, document.getLastError() );
            outFile._bFailed = SW_TRUE;
            return;
        }
        struct Span
        {
            XMLNode _node;
            size_t  _start;
        };
        const string_view allText = text;
        vector<Span>      listSpan;
        for ( const XMLNode child : document.getRoot().children() )
        {
            const optional<size_t> offset = child.getSourceOffset();
            if ( offset.has_value() == false || string_view( child.getName() ).empty() )
                continue; // 글 노드
            // 위치는 요소 이름을 가리킨다 — 태그의 `<` 부터 잘라야 뽑기가 태그로 읽는다.
            const size_t start = allText.rfind( '<', *offset );
            listSpan.push_back( Span{ child, start == string_view::npos ? 0 : start } );
        }
        // 키 칸 값은 주인 원소의 원문 위치로 그 원소를 품은 항목에 붙인다(위치 순으로 한 번 훑는다).
        vector<DataCatalogKeyUse> listUse;
        _catalogKeys.collectKeyUses( document.getRoot(), listUse );
        VectorUtil::sort<SortStability::Stable>( listUse, []( const DataCatalogKeyUse& left, const DataCatalogKeyUse& right )
        { return left._ownerOffset < right._ownerOffset; } );
        size_t     useCursor        = 0;
        const auto appendUsesBefore = [&]( size_t end, Text& inoutText )
        {
            for ( ; useCursor < listUse.size() && listUse[useCursor]._ownerOffset < end; ++useCursor )
            {
                appendKeyUse( listUse[useCursor], inoutText );
            }
        };
        // 첫 자식 앞(루트 태그)까지가 항목 밖의 글이다.
        const size_t firstStart = listSpan.empty() ? allText.size() : listSpan.front()._start;
        collectReferences( allText.substr( 0, firstStart ), assetID, outFile._text );
        appendUsesBefore( firstStart, outFile._text );
        for ( size_t index = 0; index < listSpan.size(); ++index )
        {
            const Span&       span    = listSpan[index];
            const size_t      end     = index + 1 < listSpan.size() ? listSpan[index + 1]._start : allText.size();
            const string_view element = allText.substr( span._start, end - span._start );
            if ( span._node.isNamed( rule._entryElement.c_str() ) == false )
            {
                collectReferences( element, assetID, outFile._text ); // 항목이 아닌 요소는 늘 쓰인다
                collectNamedEntries( span._node, assetID, outFile._text );
                appendUsesBefore( end, outFile._text );
                continue;
            }
            File::Entry& entry = outFile._listEntry.emplace_back();
            entry._key         = Internal::makeTabKey( rule._type, span._node.getAttributeText( rule._idAttribute.c_str() ) );
            collectReferences( element, assetID, entry._text );
            collectNamedEntries( span._node, assetID, entry._text );
            appendUsesBefore( end, entry._text );
            // 항목의 부모 칸이다 — 같은 카탈로그의 id 이고, 다른 파일이면 `파일#id` 로 참조 칸이 푼다.
            Internal::appendNamedKey( rule._type, span._node.getAttributeText( DataInheritance::kBaseAttribute ), entry._text );
        }
        for ( ; useCursor < listUse.size(); ++useCursor )
        {
            appendKeyUse( listUse[useCursor], outFile._text ); // 위치를 모르는 값은 항목 밖(늘 쓰이는 글)에 붙인다 - 더 담을 뿐 빠뜨리지 않는다
        }
    }

    bool PackDependencySet::Graph::hasDLC() const
    {
        return ContainerUtil::containsIf( _files._listDomain, []( const string& domain )
        { return AssetPaths::findDLCDomain( domain ).empty() == false; } );
    }

    string PackDependencySet::Graph::makeRuleMatchID( string_view assetID )
    {
        const AssetPaths::DomainParts parts = AssetPaths::parseDomain( assetID );
        if ( AssetPaths::isDLCPack( parts._domain ) == false )
            return string( assetID );
        return AssetPaths::makeAssetID( constant::path::kGamePack, parts._relative );
    }

    // ------------------------------------------------------------------------------
    // PackDependencySet
    // ------------------------------------------------------------------------------
    bool PackDependencySet::collect( Graph& graph, const unordered_set<string>& uniqueDeferredRoot, PackDependencySet& outResult )
    {
        outResult._uniqueIncluded.clear();
        outResult._uniqueReferencedExcluded.clear();
        PackDependencySetInternal::ReachTraversal traversal( graph, uniqueDeferredRoot, outResult._uniqueIncluded, outResult._uniqueReferencedExcluded );
        outResult._rootCount = traversal.runFromCookRoots();
        return traversal._bFailed == SW_FALSE;
    }

    bool PackDependencySet::collectBaseGame( Graph& graph, const unordered_set<string>& uniqueDeferredRoot, PackDependencySet& outResult )
    {
        outResult._uniqueIncluded.clear();
        outResult._uniqueReferencedExcluded.clear();
        PackDependencySetInternal::ReachTraversal traversal( graph, uniqueDeferredRoot, outResult._uniqueIncluded, outResult._uniqueReferencedExcluded );
        traversal._bBaseGameOnly = SW_TRUE;
        outResult._rootCount     = traversal.runFromCookRoots();
        return traversal._bFailed == SW_FALSE;
    }

    bool PackDependencySet::validateBaseGame( Graph& graph, const PackDependencySet& reach, PackDependencySet& outBaseReach )
    {
        if ( collectBaseGame( graph, {}, outBaseReach ) == false )
            return false;
        vector<string> listDLCInBase;     // 본편이 가리킨 DLC 에셋
        vector<string> listBaseInDLCOnly; // DLC 만 닿는 본편 에셋
        const auto     compare = [&]( const unordered_set<string>& uniqueBase, const unordered_set<string>& uniqueAll )
        {
            for ( const string& assetID : uniqueBase )
            {
                if ( AssetPaths::findDLCDomain( assetID ).empty() == false )
                    listDLCInBase.push_back( assetID );
            }
            for ( const string& assetID : uniqueAll )
            {
                if ( ContainerUtil::contains( uniqueBase, assetID ) == false && AssetPaths::findDLCDomain( assetID ).empty() )
                    listBaseInDLCOnly.push_back( assetID );
            }
        };
        compare( outBaseReach._uniqueIncluded, reach._uniqueIncluded );
        compare( outBaseReach._uniqueReferencedExcluded, reach._uniqueReferencedExcluded );
        VectorUtil::sort( listDLCInBase );
        VectorUtil::sort( listBaseInDLCOnly );
        for ( const string& assetID : listDLCInBase )
        {
            SW_LOG_ERROR_ID( "PackReachability.BaseGameUsesDLC", "팩 쿠킹: 본편이 DLC 의 에셋 '%#' 을 가리킨다 - 그 DLC 를 사지 않은 플레이어에게는 없다. 가리키는 쪽을 DLC 로 옮긴다", assetID );
        }
        for ( const string& assetID : listBaseInDLCOnly )
        {
            SW_LOG_ERROR_ID( "PackReachability.DLCAddsToBaseGame", "팩 쿠킹: 본편 도메인의 '%#' 을 DLC 만 쓴다 - 지금 소스로 구운 본편 팩에 없는 에셋이다. DLC 로 옮기거나 게임 쿠킹 규칙(_listAlwaysCook)에 넣어 본편이 늘 싣게 한다", assetID );
        }
        return listDLCInBase.empty() && listBaseInDLCOnly.empty();
    }

    bool PackDependencySet::validateReleasedBaseGame( Graph& graph, const PackDependencySet& reach, string_view dlcDomain, const vector<PackContentEntry>& listReleasedEntry )
    {
        // DLC 의 파일은 DLC 의 뿌리로만 닿는다(본편이 가리키면 `validateBaseGame` 이 막는다) — 그 파일들에서 다시 걸은 닿음이 DLC 가 쓰는 것이다.
        vector<string> listDLCFile;
        for ( const string& assetID : reach._uniqueIncluded )
        {
            if ( StringUtil::equals( AssetPaths::findDLCDomain( assetID ), dlcDomain, TextCase::IgnoreCase ) )
                listDLCFile.push_back( assetID );
        }
        VectorUtil::sort( listDLCFile );
        PackDependencySet use;
        if ( collectFromRoots( graph, listDLCFile, use ) == false )
            return false;
        unordered_set<PathKey> uniqueReleased;
        for ( const PackContentEntry& entry : listReleasedEntry )
        {
            uniqueReleased.insert( PackContentEntry::makePathKey( entry._path ) );
        }
        vector<string> listMissing;
        for ( const string& assetID : use._uniqueIncluded )
        {
            const bool bPackedBaseAsset = AssetPaths::findDLCDomain( assetID ).empty() && ContainerUtil::contains( reach._uniqueIncluded, assetID );
            if ( bPackedBaseAsset && ContainerUtil::contains( uniqueReleased, PackContentEntry::makePathKey( assetID ) ) == false )
                listMissing.push_back( assetID );
        }
        VectorUtil::sort( listMissing );
        for ( const string& assetID : listMissing )
        {
            SW_LOG_ERROR_ID( "PackReachability.DLCUsesUnreleasedBaseAsset", "팩 쿠킹: DLC %# 가 쓰는 본편 에셋 '%#' 이 출시한 본편 빌드의 내용 목록에 없다 - 그 에셋을 실은 본편 패치를 먼저 내보내거나 DLC 로 옮긴다", dlcDomain, assetID );
        }
        return listMissing.empty();
    }

    bool PackDependencySet::collectFromRoots( Graph& graph, const vector<string>& listRoot, PackDependencySet& outResult )
    {
        outResult._uniqueIncluded.clear();
        outResult._uniqueReferencedExcluded.clear();
        outResult._rootCount = static_cast<uint32>( listRoot.size() );
        const unordered_set<string>               uniqueNoDeferredRoot{};
        PackDependencySetInternal::ReachTraversal traversal( graph, uniqueNoDeferredRoot, outResult._uniqueIncluded, outResult._uniqueReferencedExcluded );
        for ( const string& root : listRoot )
        {
            traversal.resolve( root, "PackSceneChunk", root, PackCatalogDependency::Whole );
        }
        traversal.run();
        return traversal._bFailed == SW_FALSE;
    }

    string PackStagedSelection::makeStemKey( string_view assetID )
    {
        const string_view                        fileName = PathUtil::getFileNamePart( assetID );
        StringBuilder<constant::buffer::kMax512> builder;
        builder.appendFormat( "%#%#", assetID.substr( 0, assetID.size() - fileName.size() ), fileName.substr( 0, fileName.find( '.' ) ) );
        return builder.toString();
    }

    void PackStagedSelection::rebuild( const vector<DomainSources>& listSource, const PackDependencySet& reach, const PackShaderBinaryMap& mapShaderBinary )
    {
        const auto isUsed = [&reach]( const string& assetID )
        { return ContainerUtil::contains( reach._uniqueIncluded, assetID ) || ContainerUtil::contains( reach._uniqueReferencedExcluded, assetID ); };
        _mapSourceStem.clear();
        _uniqueUnusedShaderBinary.clear();
        for ( const DomainSources& sources : listSource )
        {
            for ( const string& assetID : sources._listExistingID )
            {
                bool& bStemUsed = _mapSourceStem.try_emplace( makeStemKey( assetID ), false ).first->second;
                bStemUsed       = bStemUsed || isUsed( assetID );
            }
        }
        for ( const auto& [binaryID, binary] : mapShaderBinary )
        {
            if ( isUsed( binary._sourceID ) == false )
                _uniqueUnusedShaderBinary.insert( binaryID );
        }
    }

    bool PackStagedSelection::isSelected( string_view domain, string_view relativePath ) const
    {
        const string assetID = AssetPaths::makeAssetID( domain, relativePath );
        if ( ShaderBinaryLocation::findBinaryFormat( assetID ).has_value() )
            return ContainerUtil::contains( _uniqueUnusedShaderBinary, assetID ) == false; // 요청 밖(스탬프 · 반사 목록)은 담는다
        const auto itSource = _mapSourceStem.find( makeStemKey( assetID ) );
        return itSource == _mapSourceStem.end() || itSource->second;
    }
} // namespace sw
