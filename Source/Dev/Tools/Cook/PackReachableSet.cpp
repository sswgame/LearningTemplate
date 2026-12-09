#include "pch.h"

#include "Dev/Tools/Cook/PackReachableSet.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Cook/ShippedRenderLayer.h"

#include "Engine/Asset/Cook/AssetCompanionRule.h"
#include "Engine/Asset/Reference/AssetReferenceFields.h"
#include "Engine/Base/EngineConstants.h"
#include "Engine/Config/PackConfig.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Graphics/Shader/Compile/ShaderSourceResolver.h"
#include "Engine/Graphics/Shader/ShaderSourceAsset.h"
#include "Engine/Object/Component/DeclarationTableSubsystem.h"
#include "Engine/Serialization/Inherit/AssetRedirect.h"
#include "Engine/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Serialization/Pack/ContentPackManifest.h"
#include "Engine/Serialization/Reference/AssetDatabase.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

namespace sw
{
    namespace
    {
        struct PackReachabilityInternal
        {
            /** @brief 게임 설정의 필수 데이터 요소와 그 속성입니다(`GameSettings::loadFromDetachedText` 가 읽는 이름 — Engine 이 GameFramework 를 볼 수 없어 이름을 여기에도 적는다). */
            static constexpr const utf8* kRequiredDataElement = "RequiredData";
            static constexpr const utf8* kRequiredDataKind    = "kind";
            static constexpr const utf8* kRequiredDataPack    = "pack";

            /** @brief 항목 부모 칸입니다(`_base` — 같은 카탈로그의 id, 다른 파일이면 `파일#id` 로 참조 칸이 푼다). */
            static constexpr const utf8* kEntryBaseAttribute = "_base";
            /** @brief 목록 원소 요소의 이름입니다(`<_listX><item>id</item></_listX>`). */
            static constexpr const utf8* kItemElement = "item";
            /** @brief 파일 이름의 줄기(첫 `.` 앞)입니다. */
            static string_view getFirstStem( string_view fileName )
            {
                const size_t dot = fileName.find( '.' );
                return dot == string_view::npos ? fileName : fileName.substr( 0, dot );
            }

            /** @brief 경로의 파일 이름입니다. */
            static string_view getFileName( string_view path )
            {
                const size_t slash = path.rfind( '/' );
                return slash == string_view::npos ? path : path.substr( slash + 1 );
            }

            /** @brief 원본 표의 열쇠(`<폴더 id>/<줄기>`)입니다. */
            static string makeSourceStemKey( string_view assetID )
            {
                const string_view                        fileName = getFileName( assetID );
                StringBuilder<constant::buffer::kMax512> builder;
                builder.appendFormat( "%#%#", assetID.substr( 0, assetID.size() - fileName.size() ), getFirstStem( fileName ) );
                return string( builder.view() );
            }

            /** @brief 두 낱말의 열쇠(`<앞>\t<뒤>` — 셰이더 표의 도메인 · 줄기, 불린 항목의 이름 공간 · id)입니다. */
            static string makeTabKey( string_view domain, string_view stem )
            {
                StringBuilder<constant::buffer::kMax256> builder;
                builder.appendFormat( "%#\t%#", domain, stem );
                return string( builder.view() );
            }

            /** @brief 항목 하나가 불렸다고 적습니다. 경로 · GUID 참조는 참조 칸이 푼다. */
            static void appendNamedKey( string_view kind, string_view id, PackReachText& inoutText )
            {
                if ( id.empty() == false && id.find( '/' ) == string_view::npos && AssetIndex::isReferenceText( id ) == false )
                    inoutText._listNamedKey.push_back( makeTabKey( kind, id ) );
            }

            /** @brief 값 @p value 를 낱말로 갈라 @p kind 의 항목으로 부릅니다. */
            static void appendNamedTokens( string_view kind, string_view value, PackReachText& inoutText )
            {
                size_t cursor = 0;
                while ( cursor < value.size() )
                {
                    const size_t start = value.find_first_not_of( XMLReadUtil::kListSeparators, cursor );
                    if ( start == string_view::npos )
                        return;
                    const size_t end = MathUtil::min( value.find_first_of( XMLReadUtil::kListSeparators, start ), value.size() );
                    appendNamedKey( kind, value.substr( start, end - start ), inoutText );
                    cursor = end;
                }
            }

            /** @brief 열린 카탈로그의 항목 하나입니다(이번 고르기에서 닿은 카탈로그 — 그래프의 항목을 가리킨다). */
            struct OpenEntry
            {
                const PackReachEntry* _pEntry{ nullptr };
                const PackReachFile*  _pCatalog{ nullptr };
            };

            /** @brief 한 번의 고르기 상태입니다. 담은 집합과 걸을 차례를 든다 — 글을 읽고 푸는 일은 그래프(`PackReachGraph`)가 파일마다 한 번만 한다. */
            struct ReachTraversal
            {
                PackReachGraph&                             _graph;
                const unordered_set<string>&                _setDeferredRoot;
                unordered_set<string>&                      _setIncluded;
                unordered_set<string>&                      _setReferencedExcluded;
                vector<string>                              _listPending;     ///< 담았고 아직 걷지 않은 파일
                unordered_set<string>                       _setWholeCatalog; ///< 모든 항목이 쓰이는 카탈로그 파일
                unordered_set<string>                       _setNamedKey;     ///< 불린 항목(`<이름 공간>\t<id>`)
                vector<string>                              _listPendingKey;  ///< 불렸고 아직 찾아보지 않은 항목
                unordered_set<const PackReachEntry*>        _setVisitedEntry;
                unordered_map<string, vector<OpenEntry>>    _mapOpenEntry;   ///< 항목 열쇠 → 열린 카탈로그의 그 항목들(연 순서)
                unordered_map<string, const PackReachFile*> _mapOpenCatalog; ///< 카탈로그 파일 id → 그 사실(주소는 그래프가 고정한다)
                uint8                                       _bFailed : 1;

                ReachTraversal( PackReachGraph& graph, const unordered_set<string>& setDeferredRoot, unordered_set<string>& setIncluded, unordered_set<string>& setReferencedExcluded )
                    : _graph{ graph }
                    , _setDeferredRoot{ setDeferredRoot }
                    , _setIncluded{ setIncluded }
                    , _setReferencedExcluded{ setReferencedExcluded }
                    , _listPending{}
                    , _setWholeCatalog{}
                    , _setNamedKey{}
                    , _listPendingKey{}
                    , _setVisitedEntry{}
                    , _mapOpenEntry{}
                    , _mapOpenCatalog{}
                    , _bFailed{ SW_FALSE }
                {
                }

                /** @brief 글 하나의 참조와 부르는 항목을 따라갑니다. */
                void follow( const PackReachText& text, const string& referrer )
                {
                    for ( const string& key : text._listNamedKey )
                    {
                        if ( _setNamedKey.insert( key ).second )
                            _listPendingKey.push_back( key );
                    }
                    for ( const PackReachReference& reference : text._listReference )
                    {
                        resolve( reference._path, referrer, reference._field, reference._reach );
                    }
                }

                /** @brief 항목 하나를 따라갑니다(한 번만). */
                void visitEntry( const PackReachEntry& entry, const string& catalogID )
                {
                    if ( _setVisitedEntry.insert( &entry ).second )
                        follow( entry._text, catalogID );
                }

                /** @brief 닿은 카탈로그를 엽니다. 항목 밖의 글은 늘 따라가고, 이미 불린 항목 · 통째로 쓰는 파일의 항목을 따라간다. */
                void openCatalog( const PackReachFile& file )
                {
                    _mapOpenCatalog[file._assetID] = &file;
                    follow( file._text, file._assetID );
                    const bool bWhole = ContainerUtil::contains( _setWholeCatalog, file._assetID );
                    for ( const PackReachEntry& entry : file._listEntry )
                    {
                        if ( bWhole || ContainerUtil::contains( _setNamedKey, entry._key ) )
                            visitEntry( entry, file._assetID );
                    }
                    for ( const PackReachEntry& entry : file._listEntry )
                    {
                        _mapOpenEntry[entry._key].push_back( OpenEntry{ &entry, &file } );
                    }
                }

                /** @brief 불린 항목을 열린 카탈로그에서 찾아 따라갑니다. 아직 열지 않은 파일은 열 때 `_setNamedKey` 로 본다. 없는 id 는 담을 것이 없다. */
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
                    if ( _setWholeCatalog.insert( assetID ).second == false )
                        return;
                    const auto catalogIter = _mapOpenCatalog.find( assetID );
                    if ( catalogIter == _mapOpenCatalog.end() )
                        return;
                    const PackReachFile& file = *catalogIter->second;
                    for ( const PackReachEntry& entry : file._listEntry )
                    {
                        visitEntry( entry, assetID );
                    }
                }

                /** @brief 담을 수 있는 파일 하나를 담습니다. 처음 담으면 걸을 차례에 넣는다. */
                void include( const string& assetID, PackCatalogReach reach )
                {
                    if ( reach == PackCatalogReach::Whole && _graph.findCatalogRule( assetID ) != nullptr )
                        markWholeCatalog( assetID );
                    if ( _setIncluded.insert( assetID ).second )
                        _listPending.push_back( assetID );
                }

                /**
                 * @brief 참조 하나(@p path — 정규화)를 풉니다. 담을 파일이면 담고, 폴더면 그 아래 전부를 담고, 제외 규칙이 뺀 원본이면 넘어간다. 아무것도 아니면 오류다.
                 * @param referrer 가리킨 쪽(오류 문구용 — 파일 id 와 칸)
                 * @param reach 이 참조가 카탈로그 파일에 닿으면 그 파일을 어떻게 쓰는가
                 */
                void resolve( const string& path, string_view referrer, string_view field, PackCatalogReach reach )
                {
                    if ( ContainerUtil::contains( _graph.getFiles()._setPackable, path ) )
                    {
                        include( path, reach );
                        return;
                    }
                    // 제외 규칙이 뺀 원본(백엔드 쿠킹본이 스테이징에 있는 셰이더 원본, 생성 머티리얼이 담기는 머티리얼 그래프 원본)은 빠진 것이 아니다.
                    if ( ContainerUtil::contains( _graph.getFiles()._setExisting, path ) )
                    {
                        _setReferencedExcluded.insert( path );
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

                /**
                 * @brief @p assetID 가 이 구성에서 쓰는 항상 담기 묶음 하나에 맞으면 true 입니다.
                 * @details 파생 뿌리 산출물(`imported/<도메인>/…`)은 원본이 속한 팩의 자리(`<도메인>/…`)로 맞춘다. 산출물은 그 팩을 따르므로 팩 루트 규칙이 그대로 닿는다.
                 */
                bool matchesAlwaysCook( const string& assetID ) const
                {
                    const string  ownerID = AssetIdentityRules::findImportedContentID( assetID );
                    const string& matched = ownerID.empty() ? assetID : ownerID;
                    for ( const PackAlwaysCookRule& rule : _graph.getRules()._listAlwaysCook )
                    {
                        if ( rule._bAutomationOnly && _graph.getFiles()._bIncludeAutomation == false )
                            continue; // 자동화 없는 배포 - 시나리오는 읽히지 않는다
                        if ( rule._scope.isApplicableTo( matched ) == false )
                            continue; // 이 팩에는 닿지 않는 규칙이다(다른 게임의 규칙 · 이 게임이 덮은 엔진 규칙)
                        if ( StringUtil::matchesAnyPathPattern( rule._listPattern, matched ) && StringUtil::matchesAnyPathPattern( rule._listExcludePattern, matched ) == false )
                            return true;
                    }
                    return false;
                }

                /** @brief @p assetID 가 자동화 전용 묶음의 파일인데 이 구성에 실행기가 없으면 true 입니다 — 매니페스트가 적은 자동화 데이터(벤치 설정)를 배포 팩에 끌고 가지 않는다. */
                bool isAutomationOnlyLeftOut( const string& assetID ) const
                {
                    if ( _graph.getFiles()._bIncludeAutomation )
                        return false;
                    for ( const PackAlwaysCookRule& rule : _graph.getRules()._listAlwaysCook )
                    {
                        if ( rule._bAutomationOnly && rule._scope.isApplicableTo( assetID ) && StringUtil::matchesAnyPathPattern( rule._listPattern, assetID ) )
                            return true;
                    }
                    return false;
                }

                /** @brief 항상 담기 묶음에 맞는 파일을 뿌리로 담습니다(제외 규칙이 뺀 원본이면 그 쿠킹본만 담도록 적는다). 뿌리 수를 돌려준다. */
                uint32 addAlwaysCookRoots()
                {
                    uint32 rootCount = 0;
                    for ( const string& assetID : _graph.getFiles()._setExisting )
                    {
                        if ( matchesAlwaysCook( assetID ) == false || ContainerUtil::contains( _setDeferredRoot, assetID ) )
                            continue;
                        ++rootCount;
                        if ( ContainerUtil::contains( _graph.getFiles()._setPackable, assetID ) )
                            include( assetID, PackCatalogReach::Whole );
                        else
                            _setReferencedExcluded.insert( assetID );
                    }
                    return rootCount;
                }

                /** @brief 코드가 상수로 읽는 에셋을 뿌리로 담습니다. 뿌리 수를 돌려준다. */
                uint32 addCodeRoots()
                {
                    for ( const string& root : _graph.getFiles()._listCodeRoot )
                    {
                        resolve( PathText::normalizePath( root ).str(), "SW_ASSET_COOK_ROOT", root, PackCatalogReach::Whole );
                    }
                    return static_cast<uint32>( _graph.getFiles()._listCodeRoot.size() );
                }

                /** @brief 배포 엔진 설정 층이 읽는 에셋(`PackReachFiles::_listConfigRoot`)을 뿌리로 담습니다. 뿌리 수를 돌려준다. */
                uint32 addConfigRoots()
                {
                    for ( const string& root : _graph.getFiles()._listConfigRoot )
                    {
                        resolve( PathText::normalizePath( root ).str(), "EngineConfig", "_listRenderPipeline", PackCatalogReach::Whole );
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
                    for ( const string& assetID : _graph.getFiles()._setExisting )
                    {
                        if ( AssetRedirect::isTable( assetID ) == false || AssetRedirect::makeTableID( assetID, AssetIdentityRules::getProjectRules()._listPackDomain ) != assetID )
                            continue;
                        if ( ContainerUtil::contains( _graph.getFiles()._setPackable, assetID ) == false )
                        {
                            SW_LOG_ERROR_ID( "PackCooker.RedirectTableExcluded", "Pack cook: the redirect table '%#' is excluded by the pack rules - replaced GUIDs would not resolve at runtime (keep it in the pack)",
                                             assetID );
                            _bFailed = true;
                            continue;
                        }
                        _setIncluded.insert( assetID );
                        ++rootCount;
                    }
                    return rootCount;
                }

                /**
                 * @brief 굽는 도메인마다 태그 · 플래그 선언 표를 담습니다. 뿌리 수를 돌려준다.
                 * @details 기동 단계(`DeclarationTableSubsystem`)가 마운트된 팩에서 이름으로 읽고 아무 참조도 표를 가리키지 않는다. 빠지면 배포본이 그 팩의 태그를 몰라 데이터 로드가 멈춘다.
                 *          언리얼 쿠커가 플러그인의 `Config/Tags/*.ini` 를 늘 싣는 자리다. 엔진 팩의 필수 표가 없거나, 있는 표를 제외 규칙이 빼면 쿠킹 오류다.
                 */
                uint32 addDeclarationTableRoots()
                {
                    uint32 rootCount = 0;
                    for ( const string& domain : _graph.getFiles()._listDomain )
                    {
                        const bool                          bEngine  = domain == constant::path::kEnginePack;
                        const optional<ContentPackManifest> manifest = loadManifest( domain, bEngine ? ManifestNeed::Required : ManifestNeed::Optional );
                        if ( manifest.has_value() == false )
                            continue;
                        for ( const DeclarationTableFile& file : DeclarationTableSubsystem::kArrTableFile )
                        {
                            const ContentPackEntry* const pEntry = manifest->findEntry( file._pKind, {} );
                            if ( pEntry == nullptr )
                            {
                                if ( file._bRequiredInEnginePack && bEngine )
                                {
                                    SW_LOG_ERROR_ID( "PackReachability.DeclarationTableMissing", "Pack cook: the engine pack manifest does not list its '%#' table - a shipped build stops at startup", file._pKind );
                                    _bFailed = true;
                                }
                                continue;
                            }
                            const string tableID = makeEntryID( domain, *pEntry );
                            if ( tableID.empty() )
                                continue;
                            if ( ContainerUtil::contains( _graph.getFiles()._setPackable, tableID ) == false )
                            {
                                SW_LOG_ERROR_ID( "PackReachability.DeclarationTableExcluded", "Pack cook: the declaration table '%#' is excluded by the pack rules - a shipped build would not know its names (keep it in the pack)",
                                                 tableID );
                                _bFailed = true;
                                continue;
                            }
                            include( tableID, PackCatalogReach::Whole );
                            ++rootCount;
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
                            resolve( root, "_listAssetLayer", root, PackCatalogReach::Whole );
                            ++rootCount;
                        }
                    }
                    return rootCount;
                }

                /** @brief 매니페스트가 꼭 있어야 하는 팩인지입니다. 게임 팩 · 의존 팩 · 엔진 팩은 있어야 하고, 그 밖의 도메인은 없으면 선언한 데이터가 없다. */
                enum class ManifestNeed : uint8
                {
                    Required,
                    Optional,
                };

                /** @brief 팩 @p packRoot 의 매니페스트 에셋 id 입니다(쿠킹 입력의 정규화한 id). */
                static string makeManifestID( string_view packRoot ) { return PathText::normalizePath( ContentPackManifest::makeAssetID( packRoot ) ).str(); }

                /** @brief 팩 @p packRoot 의 매니페스트를 쿠킹 입력에서 읽기만 합니다(담지 않는다). 팩 목록(`ContentPackList::loadWith`)이 쓴다. */
                expected<ContentPackManifest> readManifest( string_view packRoot ) const
                {
                    const string manifestID = makeManifestID( packRoot );
                    string       text;
                    if ( _graph.getSource().readText( manifestID, text ) == false )
                        return unexpected( Error{ ErrorKind::NotFound, "the pack has no readable manifest - its data cannot be found", manifestID } );
                    return ContentPackManifest::parseText( text, manifestID );
                }

                /** @brief 매니페스트 @p manifestID 를 담습니다. 담는 규칙이 빼면 오류를 남기고 false 다(배포본이 그 팩의 데이터를 찾지 못한다). */
                bool includeManifest( const string& manifestID )
                {
                    if ( ContainerUtil::contains( _graph.getFiles()._setPackable, manifestID ) == false )
                    {
                        SW_LOG_ERROR_ID( "PackReachability.ManifestExcluded", "Pack cook: the pack manifest '%#' is excluded by the pack rules - a shipped build could not find its data (keep it in the pack)", manifestID );
                        _bFailed = true;
                        return false;
                    }
                    include( manifestID, PackCatalogReach::Whole );
                    return true;
                }

                /** @brief 팩 @p packRoot 의 매니페스트를 쿠킹 입력에서 읽어 담습니다. 틀렸거나, 꼭 있어야 하는데 없으면 오류를 남기고 없음이다. */
                optional<ContentPackManifest> loadManifest( string_view packRoot, ManifestNeed need = ManifestNeed::Required )
                {
                    const string manifestID = makeManifestID( packRoot );
                    if ( need == ManifestNeed::Optional && ContainerUtil::contains( _graph.getFiles()._setExisting, manifestID ) == false )
                        return nullopt;
                    expected<ContentPackManifest> manifest = readManifest( packRoot );
                    if ( manifest.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "PackReachability.ManifestInvalid", "Pack cook: pack %# - %# '%#'", packRoot, manifest.error().message(), manifest.error().detail() );
                        _bFailed = true;
                        return nullopt;
                    }
                    if ( includeManifest( manifestID ) == false )
                        return nullopt;
                    return std::move( *manifest );
                }

                /**
                 * @brief 팩 @p packRoot 가 싣는 팩 목록(`ContentPackList`, 런타임 `ContentPackManifest::resolveKind` 와 같은 규칙)을 쿠킹 입력에서 읽습니다. 못 읽으면 오류를 남기고 없음이다.
                 * @details 매니페스트는 여기서 담지 않는다 — 자동화 전용 팩(`automationOnly`)은 자동화를 담지 않는 쿠킹에서 도메인부터 빠져 담을 수 없다. 담는 쪽이 팩마다 `includeManifest` 로 고른다.
                 *          부르는 쪽이 없음을 받으면 실패로 둔다(`_bFailed`).
                 */
                optional<ContentPackList> loadPackList( string_view packRoot ) const
                {
                    expected<ContentPackList> list = ContentPackList::loadWith( packRoot, [this]( string_view listedRoot )
                    { return readManifest( listedRoot ); } );
                    if ( list.has_value() )
                        return std::move( *list );
                    SW_LOG_ERROR_ID( "PackReachability.PackListUnreadable", "Pack cook: the packs of %# could not be listed - %# '%#'", packRoot, list.error().message(), list.error().detail() );
                    return nullopt;
                }

                /** @brief 목록의 팩 @p pack 이 이 쿠킹이 담는 팩이면 true 입니다. 자동화 전용 팩은 자동화를 담는 쿠킹(`_bIncludeAutomation`)만 담는다. */
                bool isCookedPack( const ContentPackListEntry& pack ) const { return pack._manifest.isAutomationOnly() == false || _graph.getFiles()._bIncludeAutomation; }

                /** @brief 매니페스트 줄 @p entry 의 에셋 id 입니다. GUID 는 쿠킹 입력(`IPackReachSource::tryFindAssetID`)에서 푼다. 못 풀면 오류를 남기고 빈 글이다. */
                string makeEntryID( string_view packRoot, const ContentPackEntry& entry )
                {
                    string           guidAssetID;
                    const bool       bFound  = entry._guid.has_value() && _graph.getSource().tryFindAssetID( *entry._guid, guidAssetID );
                    expected<string> assetID = ContentPackManifest::makeEntryID( packRoot, entry, bFound ? optional<string>{ std::move( guidAssetID ) } : nullopt );
                    if ( assetID.has_value() )
                        return PathText::normalizePath( PathText::trimTrailingSlashes( *assetID ) ).str();
                    SW_LOG_ERROR_ID( "PackReachability.ManifestEntryUnresolved", "Pack cook: %# - %# '%#'", ContentPackManifest::makeAssetID( packRoot ), assetID.error().message(), assetID.error().detail() );
                    _bFailed = true;
                    return {};
                }

                /**
                 * @brief 굽는 게임마다 그 게임이 싣는 팩(`ContentPackList`)의 매니페스트 줄(카탈로그 · 미니게임 · 게임 설정)을 뿌리로 담고, 게임 설정의 `<RequiredData kind pack>` 이 가리키는 팩의 줄을 담습니다. 뿌리 수를 돌려준다.
                 * @details 런타임이 같은 목록으로 찾으므로(`GamePackDataUtil`) 목록의 매니페스트에 적은 것이 곧 런타임이 이름 없이 읽는 것이다. 다른 팩 데이터는 이름이 불린 항목만 쓰인다(`PackCatalogReach::Named`).
                 *          공용 팩(`constant::path::kArrSharedPack`)은 게임과 상관없이 늘 굽는 팩이라 그 줄은 여기서 담지 않는다 — 선언 표는 `addDeclarationTableRoots`, 데이터는 `<RequiredData>` 가 이름 불린 항목만 담는다.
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
                            _bFailed = true;
                            continue;
                        }
                        for ( const ContentPackListEntry& pack : packs->getPacks() )
                        {
                            const bool bShared = std::find_if( std::begin( constant::path::kArrSharedPack ), std::end( constant::path::kArrSharedPack ), [&pack]( const utf8* pShared )
                            { return StringUtil::equals( pack._packRoot, pShared, TextCase::IgnoreCase ); } ) != std::end( constant::path::kArrSharedPack );
                            if ( bShared || isCookedPack( pack ) == false || includeManifest( makeManifestID( pack._packRoot ) ) == false )
                                continue;
                            for ( const ContentPackEntry& entry : pack._manifest.getEntries() )
                            {
                                const string entryID = makeEntryID( pack._packRoot, entry );
                                if ( entryID.empty() || isAutomationOnlyLeftOut( entryID ) )
                                    continue;
                                resolve( entryID, ContentPackManifest::makeAssetID( pack._packRoot ), entry._kind, PackCatalogReach::Whole );
                                ++rootCount;
                            }
                        }
                        const expected<ContentPackKindMatch> settingsEntry = packs->findKind( constant::path::kGameSettingsKind, {} );
                        if ( settingsEntry.has_value() == false )
                        {
                            SW_LOG_ERROR_ID( "PackReachability.GameSettingsMissing", "Pack cook: game pack %# has no game settings - %# '%#'", gameDomain, settingsEntry.error().message(), settingsEntry.error().detail() );
                            _bFailed = true;
                            continue;
                        }
                        const string settingsID = makeEntryID( *settingsEntry->_pPackRoot, *settingsEntry->_pEntry );
                        if ( settingsID.empty() )
                            continue;
                        string text;
                        if ( _graph.getSource().readText( settingsID, text ) == false )
                        {
                            SW_LOG_ERROR_ID( "PackReachability.GameSettingsUnreadable", "Pack cook: game settings '%#' could not be read", settingsID );
                            _bFailed = true;
                            continue;
                        }
                        XMLDocument document;
                        if ( document.parse( text, settingsID ) == false )
                        {
                            SW_LOG_ERROR_ID( "PackReachability.GameSettingsInvalid", "Pack cook: game settings '%#' is not valid XML - %#", settingsID, document.getLastError() );
                            _bFailed = true;
                            continue;
                        }
                        for ( XMLNode line = document.getRoot().findChild( kRequiredDataElement ); line.isValid(); line = line.findNextSibling( kRequiredDataElement ) )
                        {
                            rootCount += addRequiredData( *packs, settingsID, line.getAttributeText( kRequiredDataKind ), line.getAttributeText( kRequiredDataPack ) );
                        }
                    }
                    return rootCount;
                }

                /** @brief 필수 데이터 한 줄을 팩 @p pack 이 싣는 팩 목록으로 풉니다(런타임 `GamePack::makeRequiredDataPath` 와 같다). 그 팩이 게임의 팩 목록 @p gamePacks 에 없거나 종류를 적지 않았으면 오류다. */
                uint32 addRequiredData( const ContentPackList& gamePacks, const string& settingsID, string_view kind, string_view pack )
                {
                    if ( kind.empty() || pack.empty() )
                    {
                        SW_LOG_ERROR_ID( "PackReachability.RequiredDataNeedsBoth", "Pack cook: %#: <RequiredData> needs both kind and pack (kind='%#' pack='%#')", settingsID, kind, pack );
                        _bFailed = true;
                        return 0;
                    }
                    if ( gamePacks.contains( pack ) == false )
                    {
                        SW_LOG_ERROR_ID( "PackReachability.RequiredDataPackNotDependency", "Pack cook: %#: <RequiredData pack=\"%#\"> is not in the game's pack list (game pack and its <Depends>)", settingsID, pack );
                        _bFailed = true;
                        return 0;
                    }
                    const optional<ContentPackList> packs = loadPackList( pack );
                    if ( packs.has_value() == false )
                    {
                        _bFailed = true;
                        return 0;
                    }
                    const expected<ContentPackKindMatch> entry = packs->findKind( kind, {} );
                    if ( entry.has_value() == false )
                    {
                        SW_LOG_ERROR_ID( "PackReachability.RequiredDataKindUnknown", "Pack cook: %#: <RequiredData kind=\"%#\"> - %# '%#'", settingsID, kind, entry.error().message(), entry.error().detail() );
                        _bFailed = true;
                        return 0;
                    }
                    if ( includeManifest( makeManifestID( *entry->_pPackRoot ) ) == false )
                        return 0;
                    const string path = makeEntryID( *entry->_pPackRoot, *entry->_pEntry );
                    if ( path.empty() )
                        return 0;
                    resolve( path, settingsID, kRequiredDataElement, PackCatalogReach::Named ); // 데이터를 읽는다는 뜻일 뿐이다 - 어느 항목을 쓰는지는 id 칸이 말한다
                    return 1;
                }

                /** @brief 담은 파일 하나의 곁 파일과 참조를 따라갑니다. */
                void visit( const string& assetID )
                {
                    const PackReachFile& file = _graph.getFile( assetID );
                    if ( file._bFailed == SW_TRUE )
                        _bFailed = SW_TRUE;
                    for ( const string& companion : file._listCompanion )
                    {
                        include( companion, PackCatalogReach::Whole );
                    }
                    if ( file._bEntryCatalog == SW_TRUE )
                        openCatalog( file );
                    else
                        follow( file._text, assetID );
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
} // namespace sw

namespace sw
{
    // ------------------------------------------------------------------------------
    // PackReachFiles
    // ------------------------------------------------------------------------------
    bool PackReachFiles::collectConfigRoots()
    {
        // 모든 플랫폼 층을 담는다. 셰이더 쿠킹(`ShaderCookRequestCollector`)도 같은 합집합으로 굽는다.
        vector<ShippedRenderLayer> listLayer;
        if ( ShippedRenderLayer::collect( listLayer ) == false )
            return false;
        ShippedRenderLayer::collectPipelinePaths( listLayer, _listConfigRoot );
        return true;
    }

    // ------------------------------------------------------------------------------
    // PackReachGraph
    // ------------------------------------------------------------------------------
    PackReachGraph::PackReachGraph( const AssetReferenceFields& params, const DataCatalogReferenceRules& catalogKeys, const PackCookRules& rules, const PackReachFiles& files,
                                    const IPackReachSource& source )
        : _params{ params }
        , _catalogKeys{ catalogKeys }
        , _rules{ rules }
        , _files{ files }
        , _source{ source }
        , _setUnfollowedField{}
        , _mapIDFieldKind{}
        , _mapTagKind{}
        , _mapPackableUnder{}
        , _setExistingFolder{}
        , _mapFile{}
    {
        // 파일마다 조상 폴더(`a/b/c.x` → `a/b` · `a`)를 한 번 색인한다 — 폴더 참조마다 파일 목록 전체를 훑지 않는다.
        for ( const string& assetID : files._setPackable )
        {
            for ( size_t slash = assetID.rfind( '/' ); slash != string::npos && slash > 0; slash = assetID.rfind( '/', slash - 1 ) )
            {
                _mapPackableUnder[assetID.substr( 0, slash )].push_back( assetID );
            }
        }
        for ( const string& assetID : files._setExisting )
        {
            for ( size_t slash = assetID.rfind( '/' ); slash != string::npos && slash > 0; slash = assetID.rfind( '/', slash - 1 ) )
            {
                _setExistingFolder.insert( assetID.substr( 0, slash ) );
            }
        }
        for ( const string& field : rules._listUnfollowedField )
        {
            _setUnfollowedField.insert( field );
        }
        for ( const PackEntryIDField& idField : rules._listEntryIDField )
        {
            _mapIDFieldKind[idField._field].push_back( &idField );
        }
        for ( const PackEntryCatalog& catalog : rules._listEntryCatalog )
        {
            if ( catalog._catalogKeyTag.empty() == false )
                _mapTagKind.try_emplace( catalog._catalogKeyTag, &catalog._kind );
        }
    }

    PackReachGraph::~PackReachGraph() = default;

    const PackReachFile& PackReachGraph::getFile( const string& assetID )
    {
        const auto [fileIter, bInserted] = _mapFile.try_emplace( assetID, nullptr );
        if ( bInserted )
        {
            fileIter->second           = make_unique<PackReachFile>();
            fileIter->second->_assetID = assetID;
            loadFile( assetID, *fileIter->second );
        }
        return *fileIter->second;
    }

    const vector<string>* PackReachGraph::findPackableUnder( const string& path ) const
    {
        const auto underIter = _mapPackableUnder.find( path );
        return underIter != _mapPackableUnder.end() ? &underIter->second : nullptr;
    }

    const PackEntryCatalog* PackReachGraph::findCatalogRule( string_view assetID ) const
    {
        for ( const PackEntryCatalog& rule : _rules._listEntryCatalog )
        {
            StringBuilder<constant::buffer::kMax256> suffix;
            suffix.appendFormat( "/%#", rule._path );
            if ( StringUtil::endsWith( assetID, suffix.view() ) )
                return &rule;
        }
        return nullptr;
    }

    const string* PackReachGraph::findIDFieldKind( string_view fieldName, string_view assetID ) const
    {
        const auto itField = ContainerUtil::find( _mapIDFieldKind, fieldName );
        if ( itField == _mapIDFieldKind.end() )
            return nullptr;
        for ( const PackEntryIDField* pField : itField->second )
        {
            if ( pField->_scope.isApplicableTo( assetID ) )
                return &pField->_kind;
        }
        return nullptr;
    }

    void PackReachGraph::collectNamedEntries( XMLNode node, const string& assetID, PackReachText& inoutText ) const
    {
        using Internal = PackReachabilityInternal;
        for ( XMLAttribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            const string* pKind = findIDFieldKind( attribute.getName(), assetID );
            if ( pKind != nullptr )
                Internal::appendNamedTokens( *pKind, attribute.getValue(), inoutText );
        }
        for ( XMLNode child = node.findChild(); child.isValid(); child = child.findNextSibling() )
        {
            const string* pKind = findIDFieldKind( child.getName(), assetID );
            if ( pKind != nullptr )
            {
                Internal::appendNamedTokens( *pKind, child.getText(), inoutText );
                for ( XMLNode item = child.findChild( Internal::kItemElement ); item.isValid(); item = item.findNextSibling( Internal::kItemElement ) )
                {
                    Internal::appendNamedTokens( *pKind, item.getText(), inoutText );
                }
            }
            collectNamedEntries( child, assetID, inoutText );
        }
    }

    void PackReachGraph::appendKeyUse( const DataCatalogKeyUse& use, PackReachText& inoutText ) const
    {
        const auto itKind = ContainerUtil::find( _mapTagKind, use._pField->_tag );
        if ( itKind != _mapTagKind.end() )
            PackReachabilityInternal::appendNamedTokens( *itKind->second, use._id, inoutText );
    }

    void PackReachGraph::collectReferences( string_view text, const string& assetID, PackReachText& inoutText ) const
    {
        vector<AssetReference> listReference;
        _params.extract( text, AssetReferenceFields::getSyntaxOf( assetID ), listReference );
        for ( AssetReference& reference : listReference )
        {
            if ( ContainerUtil::contains( _setUnfollowedField, reference._field ) || _params.isChecked( reference._path ) == false )
                continue;
            const size_t after  = reference._offset + reference._length;
            const bool   bEntry = after < text.size() && text[after] == '#';
            if ( bEntry )
            {
                const PackEntryCatalog* pRule = findCatalogRule( reference._path );
                if ( pRule != nullptr )
                {
                    const string_view rest = text.substr( after + 1 );
                    PackReachabilityInternal::appendNamedKey( pRule->_kind, rest.substr( 0, MathUtil::min( rest.find_first_of( ",; \t\r\n\"'<" ), rest.size() ) ), inoutText );
                }
            }
            inoutText._listReference.push_back( PackReachReference{ std::move( reference._path ), std::move( reference._field ), bEntry ? PackCatalogReach::Named : PackCatalogReach::Whole } );
        }
    }

    void PackReachGraph::loadFile( const string& assetID, PackReachFile& outFile )
    {
        vector<string> listCompanion;
        AssetCompanionRule::appendCompanionPaths( assetID, listCompanion );
        for ( const string& companion : listCompanion )
        {
            string normalized = PathText::normalizePath( companion ).str();
            if ( ContainerUtil::contains( _files._setPackable, normalized ) )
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
        if ( ( _mapIDFieldKind.empty() && _mapTagKind.empty() ) || AssetReferenceFields::getSyntaxOf( assetID ) != AssetReferenceSyntax::XML )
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

    void PackReachGraph::readCatalog( const PackEntryCatalog& rule, const string& assetID, const string& text, PackReachFile& outFile )
    {
        using Internal         = PackReachabilityInternal;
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
        for ( XMLNode child = document.getRoot().findChild(); child.isValid(); child = child.findNextSibling() )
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
        std::stable_sort( listUse.begin(), listUse.end(), []( const DataCatalogKeyUse& left, const DataCatalogKeyUse& right )
        { return left._ownerOffset < right._ownerOffset; } );
        size_t     useCursor        = 0;
        const auto appendUsesBefore = [&]( size_t end, PackReachText& inoutText )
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
            PackReachEntry& entry = outFile._listEntry.emplace_back();
            entry._key            = Internal::makeTabKey( rule._kind, span._node.getAttributeText( rule._idAttribute.c_str() ) );
            collectReferences( element, assetID, entry._text );
            collectNamedEntries( span._node, assetID, entry._text );
            appendUsesBefore( end, entry._text );
            Internal::appendNamedKey( rule._kind, span._node.getAttributeText( Internal::kEntryBaseAttribute ), entry._text );
        }
        for ( ; useCursor < listUse.size(); ++useCursor )
        {
            appendKeyUse( listUse[useCursor], outFile._text ); // 위치를 모르는 값은 항목 밖(늘 쓰이는 글)에 붙인다 - 더 담을 뿐 빠뜨리지 않는다
        }
    }

    // ------------------------------------------------------------------------------
    // PackReachableSet
    // ------------------------------------------------------------------------------
    bool PackReachableSet::collect( PackReachGraph& graph, const unordered_set<string>& setDeferredRoot, PackReachableSet& outResult )
    {
        outResult._setIncluded.clear();
        outResult._setReferencedExcluded.clear();
        outResult._rootCount = 0;
        PackReachabilityInternal::ReachTraversal traversal( graph, setDeferredRoot, outResult._setIncluded, outResult._setReferencedExcluded );
        outResult._rootCount += traversal.addCodeRoots();
        outResult._rootCount += traversal.addConfigRoots();
        outResult._rootCount += traversal.addAlwaysCookRoots();
        outResult._rootCount += traversal.addRequiredDataRoots();
        outResult._rootCount += traversal.addRedirectTableRoots();
        outResult._rootCount += traversal.addDeclarationTableRoots();
        outResult._rootCount += traversal.addLayerRoots();
        traversal.run();
        return traversal._bFailed == SW_FALSE;
    }

    bool PackReachableSet::collectFromRoots( PackReachGraph& graph, const vector<string>& listRoot, PackReachableSet& outResult )
    {
        outResult._setIncluded.clear();
        outResult._setReferencedExcluded.clear();
        outResult._rootCount = static_cast<uint32>( listRoot.size() );
        const unordered_set<string>              setNoDeferredRoot{};
        PackReachabilityInternal::ReachTraversal traversal( graph, setNoDeferredRoot, outResult._setIncluded, outResult._setReferencedExcluded );
        for ( const string& root : listRoot )
        {
            traversal.resolve( root, "PackSceneChunk", root, PackCatalogReach::Whole );
        }
        traversal.run();
        return traversal._bFailed == SW_FALSE;
    }

    void PackStagedSelection::build( const vector<PackDomainSources>& listSources, const PackReachableSet& reach )
    {
        _mapSourceStem.clear();
        _mapShaderStem.clear();
        for ( const PackDomainSources& sources : listSources )
        {
            const string domain = PathText::normalizePath( sources._domain ).str();
            for ( const string& assetID : sources._listExistingID )
            {
                const bool bUsed     = ContainerUtil::contains( reach._setIncluded, assetID ) || ContainerUtil::contains( reach._setReferencedExcluded, assetID );
                bool&      bStemUsed = _mapSourceStem.try_emplace( PackReachabilityInternal::makeSourceStemKey( assetID ), false ).first->second;
                bStemUsed            = bStemUsed || bUsed;
                if ( ShaderSourceAsset::kAssetType.findSuffix( assetID ) == nullptr )
                    continue; // 바이너리는 원본(`ShaderSourceAsset`)마다 나온다 — include 조각(`ShaderIncludeAsset`)은 쿠킹 입력일 뿐이다
                const string_view fileName    = PackReachabilityInternal::getFileName( assetID );
                bool&             bShaderUsed = _mapShaderStem.try_emplace( PackReachabilityInternal::makeTabKey( domain, PackReachabilityInternal::getFirstStem( fileName ) ), false ).first->second;
                bShaderUsed                   = bShaderUsed || bUsed;
            }
        }
    }

    bool PackStagedSelection::isSelected( string_view domain, string_view relativePath ) const
    {
        const string assetID = AssetPaths::makeAssetID( domain, relativePath );
        if ( ShaderBinaryLocation::findBinaryFormat( assetID ).has_value() )
        {
            const string      normalizedDomain = PathText::normalizePath( domain ).str();
            const string_view fileName         = PackReachabilityInternal::getFileName( assetID );
            // 가장 긴 줄기부터 - `post_bloom_ps` 는 `post` 가 아니라 `post_bloom` 의 것이다.
            for ( size_t underscore = fileName.rfind( '_' ); underscore != string_view::npos && underscore > 0; underscore = fileName.rfind( '_', underscore - 1 ) )
            {
                const auto itStem = _mapShaderStem.find( PackReachabilityInternal::makeTabKey( normalizedDomain, fileName.substr( 0, underscore ) ) );
                if ( itStem != _mapShaderStem.end() )
                    return itStem->second;
            }
            return true; // 스탬프 · 반사 목록 같은 폴더 공용 파일
        }
        const auto itSource = _mapSourceStem.find( PackReachabilityInternal::makeSourceStemKey( assetID ) );
        return itSource == _mapSourceStem.end() || itSource->second;
    }
} // namespace sw
