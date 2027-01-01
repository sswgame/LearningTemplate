#include "pch.h"

#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/scoped_lock.h"
#include "Core/Container/unordered_map.h"
#include "Core/Delegate/Subscription.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/Subsystem/EngineSubsystemRegistration.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Content/IAssetTypeSource.h"
#include "Engine/Data/Content/IDirectoryWatcher.h"
#include "Engine/Data/Content/Pack/PackManager.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

namespace sw
{
    /** @brief 매니페스트 머리(`<ContentPack automationOnly dlcAppID/>`)입니다. */
    REFLECT()
    struct ContentPackParams
    {
        REFLECT_BODY();

        PROPERTY()
        bool _bAutomationOnly{ SW_FALSE }; ///< 참이면 자동화 · 편집기 전용 팩이다(배포본에 싣지 않는다)
        PROPERTY()
        uint32 _dlcAppID{ 0 }; ///< 스토어의 DLC AppID. 0 이면 DLC 가 아니다
    };

    /** @brief 매니페스트의 데이터 한 줄(`<Data owner asset/>` 또는 `<Data type owner folder/>`)입니다. 종류는 폴더 줄만 적는다. */
    REFLECT()
    struct ContentPackDataParams
    {
        REFLECT_BODY();

        PROPERTY()
        string _type{};
        PROPERTY()
        string _owner{};
        PROPERTY()
        string _asset{};
        PROPERTY()
        string _folder{};
    };

    namespace
    {
        struct ContentPackManifestInternal
        {
            static constexpr const utf8* kRootName    = "ContentPack";
            static constexpr const utf8* kDataName    = "Data";
            static constexpr const utf8* kDependsName = "Depends";

            static constexpr AssetSuffix kArrAssetSuffix[] = {
                { ContentPackManifest::kFileSuffix, AssetSuffixRole::Plain },
            };

            /** @brief 팩 안 폴더 글입니다. 비었거나 절대 경로이거나 `..` 로 팩을 벗어나면 false 입니다. */
            static bool isInPackFolder( string_view folder ) { return folder.empty() == false && PathUtil::isAbsolutePath( folder ) == false && PathUtil::hasParentComponent( folder ) == false; }

            /** @brief 팩 @p packRoot 의 줄 @p entry 의 에셋 id 입니다. GUID 는 에셋 색인으로 푼다. */
            static expected<string> resolveEntry( string_view packRoot, const ContentPackEntry& entry )
            {
                return ContentPackManifest::makeEntryID( packRoot, entry, entry._guid.and_then( AssetIndex::resolve ) );
            }

            /** @brief 에셋 @p assetID 가 팩 @p packRoot 안(루트 자체는 아님)이면 true 입니다. */
            static bool isInPack( string_view packRoot, string_view assetID )
            {
                return PathUtil::isPathUnderRoot( PathRules::trimTrailingSlashes( packRoot ), assetID, RootInclusion::ExcludeRoot );
            }

            /** @brief 두 팩 루트가 같은 팩인지 봅니다(끝 `/` 를 떼고 대소문자를 가리지 않는다). 팩 루트 비교는 모두 이 판정 하나를 쓴다. */
            static bool isSamePackRoot( string_view left, string_view right )
            {
                return StringUtil::equals( PathRules::trimTrailingSlashes( left ), PathRules::trimTrailingSlashes( right ), TextCase::IgnoreCase );
            }
        };

        /**
         * @class ContentPackTypeSource
         * @brief 콘텐츠 팩들의 매니페스트로 지은 표 하나(GUID → 종류 · 팩 · 소유, 폴더 줄)로 `IAssetTypeSource` 를 답합니다.
         * @details 표는 팩을 붙이고 뗄 때(`invalidate`) 더러워지고, 다음 판정이 한 번 다시 짓는다. 붙인 디스크 도메인(테스트 픽스처 · 도구)이 바뀌어도 다시 짓는다.
         *          판정은 에셋 참조를 풀 때마다 불리고 작업 스레드에서도 불리므로 표는 잠금 아래 둔다. 매니페스트 감시는 게임 스레드의 `invalidate` 만 건다.
         */
        class ContentPackTypeSource final : public IAssetTypeSource
        {
        public:
            ContentPackTypeSource()
                : _mutex{}
                , _bDirty{ SW_TRUE }
                , _mapGUID{}
                , _listFolder{}
                , _builtDiskDomainGeneration{ 0 }
                , _listAddedPackRoot{}
                , _mapPackList{}
                , _packListEpoch{ 0 }
                , _packListDiskDomainGeneration{ 0 }
                , _listWatch{}
            {
            }

            /**
             * @brief 게임 팩 @p gamePackRoot 의 팩 목록입니다. 처음 물을 때 읽어 들고 있다가, 종류 표와 같은 때(팩을 붙이고 뗄 때 · 매니페스트를 고칠 때 · 디스크 도메인이 바뀔 때) 버린다.
             * @details 미니게임 정의 · 종류를 풀 때마다 매니페스트 수십 개를 다시 읽지 않는다. 읽기는 잠금 밖에서 하고, 그 사이 버려졌으면 담지 않는다(낡은 목록을 남기지 않는다).
             *          목록은 바뀌지 않는 공유 판이라 잠금 안에서는 참조 수만 올린다. 버린 뒤에도 쥔 쪽의 판은 살아 있다.
             */
            expected<shared_ptr<const ContentPackList>> findPackList( string_view gamePackRoot ) const
            {
                const uint64 generation = engine::EngineScopeUtil::getSubsystem<AssetPaths>().getDiskDomainGeneration();
                const string key        = StringUtil::toLower( PathRules::trimTrailingSlashes( gamePackRoot ) );
                uint64       epoch      = 0;
                {
                    scoped_lock<mutex> lock{ _mutex };
                    if ( generation != _packListDiskDomainGeneration )
                        clearPackListsLocked( generation );
                    const auto found = _mapPackList.find( key );
                    if ( found != _mapPackList.end() )
                        return found->second;
                    epoch = _packListEpoch;
                }
                expected<ContentPackList> list = ContentPackList::load( gamePackRoot );
                if ( list.has_value() == false )
                    return unexpected( list.error() );
                shared_ptr<const ContentPackList> pList = sw::make_shared<ContentPackList>( std::move( *list ) );
                scoped_lock<mutex>                lock{ _mutex };
                if ( epoch == _packListEpoch )
                    _mapPackList.insert_or_assign( key, pList );
                return pList;
            }

            bool tryGetDeclaration( string_view assetID, IAssetTypeSource::Declaration& outDeclaration ) const override
            {
                // 붙인 디스크 도메인(테스트 픽스처 · 도구)도 팩이다. 판정마다 목록을 복사하지 않고 세대만 견준다 — 바뀌었을 때만 목록을 읽어 다시 짓는다.
                const AssetPaths&         assetPaths = engine::EngineScopeUtil::getSubsystem<AssetPaths>();
                const uint64              generation = assetPaths.getDiskDomainGeneration();
                const optional<AssetGUID> guid       = AssetIndex::resolveGUID( assetID );
                rebuildIfStale( generation );
                scoped_lock<mutex> lock{ _mutex };
                if ( guid.has_value() )
                {
                    const auto found = _mapGUID.find( *guid );
                    if ( found != _mapGUID.end() )
                    {
                        outDeclaration       = found->second;
                        outDeclaration._type = ContentPackManifest::makeAssetType( assetID );
                        return true;
                    }
                }
                for ( const pair<string, IAssetTypeSource::Declaration>& folder : _listFolder )
                {
                    if ( PathUtil::isPathUnderRoot( folder.first, assetID, RootInclusion::ExcludeRoot ) )
                    {
                        outDeclaration = folder.second;
                        return true;
                    }
                }
                return false;
            }

            expected<string> resolveType( string_view packRoot, string_view type, string_view owner ) const override { return ContentPackManifest::resolveType( packRoot, type, owner ); }

            void invalidate() override
            {
                vector<string> listPackRoot;
                vector<string> listGamePackRoot;
                {
                    scoped_lock<mutex> lock{ _mutex };
                    _bDirty      = SW_TRUE;
                    listPackRoot = _listAddedPackRoot;
                    for ( const auto& [key, pList] : _mapPackList )
                    {
                        listGamePackRoot.emplace_back( pList->getPacks().front()._packRoot );
                    }
                    clearPackListsLocked( _packListDiskDomainGeneration );
                }
                // 플레이 중 첫 판정이 읽지 않게 표와, 들고 있던 팩 목록을 여기서 다시 읽는다. 엔진 기동의 첫 호출은 `AssetPaths` 가 스코프에 오르기 전이라 색인을 짓는 호출이 맡는다.
                const AssetPaths* const pAssetPaths = engine::EngineScopeUtil::findSubsystem<AssetPaths>();
                if ( pAssetPaths != nullptr )
                {
                    rebuildIfStale( pAssetPaths->getDiskDomainGeneration() );
                    for ( const string& gamePackRoot : listGamePackRoot )
                    {
                        (void)findPackList( gamePackRoot ); // 못 읽은 목록은 담기지 않아 다음에 묻는 쪽이 오류를 받는다
                    }
                }
                // 매니페스트를 고치면 다시 짓는다(개발 구성 — 감시 창구가 없으면 걸지 않는다). 팩 목록이 바뀌었을 수 있어 감시를 모두 다시 건다.
                _listWatch.clear();
                IDirectoryWatcher* const pWatch = engine::EngineScopeUtil::findSubsystem<IDirectoryWatcher>();
                vector<string>           listContentPack;
                if ( pWatch == nullptr || ContentPackManifest::collectContentPackRoots( listContentPack ) == false )
                    return;
                listPackRoot.insert( listPackRoot.end(), listContentPack.begin(), listContentPack.end() );
                for ( const string& packRoot : listPackRoot )
                {
                    Subscription watch = pWatch->watchAssetFolder( packRoot, { string( ContentPackManifest::kFileSuffix ) }, SW_DELEGATE_METHOD( IDirectoryWatcher::ChangedDelegate, &ContentPackTypeSource::markDirty, this ) );
                    if ( watch.isActive() )
                        _listWatch.push_back( std::move( watch ) );
                }
            }

            void addPackRoot( string_view packRoot ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                VectorUtil::addUnique( _listAddedPackRoot, packRoot );
                _bDirty = SW_TRUE;
                clearPackListsLocked( _packListDiskDomainGeneration );
            }

            void removePackRoot( string_view packRoot ) override
            {
                scoped_lock<mutex> lock{ _mutex };
                (void)VectorUtil::removeIf( _listAddedPackRoot, [packRoot]( const string& added )
                { return added == packRoot; } );
                _bDirty = SW_TRUE;
                clearPackListsLocked( _packListDiskDomainGeneration );
            }

        private:
            void markDirty()
            {
                scoped_lock<mutex> lock{ _mutex };
                _bDirty = SW_TRUE;
                clearPackListsLocked( _packListDiskDomainGeneration );
            }

            /** @brief 들고 있던 팩 목록을 버리고 세대를 올립니다(잠금 안). @p diskDomainGeneration 은 그 뒤 목록이 기대는 디스크 도메인 세대다. */
            void clearPackListsLocked( uint64 diskDomainGeneration ) const SW_REQUIRES_LOCK( _mutex )
            {
                _mapPackList.clear();
                ++_packListEpoch;
                _packListDiskDomainGeneration = diskDomainGeneration;
            }

            /**
             * @brief 표가 낡았으면 팩마다 매니페스트를 읽어 다시 짓습니다. 읽기 · 로그는 잠금 밖에서 한다(잠금 안에서 로그를 남기면 단언이다).
             * @details 읽는 사이 버려졌으면(`_packListEpoch`) 담지 않고 다시 읽는다.
             */
            void rebuildIfStale( uint64 diskDomainGeneration ) const
            {
                while ( true )
                {
                    vector<string> listAddedPackRoot;
                    uint64         epoch = 0;
                    {
                        scoped_lock<mutex> lock{ _mutex };
                        if ( _bDirty == SW_FALSE && diskDomainGeneration == _builtDiskDomainGeneration )
                            return;
                        listAddedPackRoot = _listAddedPackRoot;
                        epoch             = _packListEpoch;
                    }
                    unordered_map<AssetGUID, IAssetTypeSource::Declaration> mapGUID;
                    vector<pair<string, IAssetTypeSource::Declaration>>     listFolder;
                    readDeclarations( listAddedPackRoot, mapGUID, listFolder );
                    scoped_lock<mutex> lock{ _mutex };
                    if ( epoch != _packListEpoch )
                        continue;
                    _mapGUID                   = std::move( mapGUID );
                    _listFolder                = std::move( listFolder );
                    _builtDiskDomainGeneration = diskDomainGeneration;
                    _bDirty                    = SW_FALSE;
                    return;
                }
            }

            /** @brief 콘텐츠 팩 · 붙인 디스크 도메인 · @p listAddedPackRoot 의 매니페스트가 선언한 줄을 모읍니다. 매니페스트가 없는 팩은 선언한 것이 없다. 두 팩이 같은 GUID 를 선언하면 먼저 읽은 팩이 남고 오류다. */
            static void readDeclarations( const vector<string>& listAddedPackRoot, unordered_map<AssetGUID, IAssetTypeSource::Declaration>& outMapGUID,
                                          vector<pair<string, IAssetTypeSource::Declaration>>& outListFolder )
            {
                vector<string> listPackRoot;
                if ( ContentPackManifest::collectContentPackRoots( listPackRoot ) == false )
                    SW_LOG_ERROR_ID( "ContentPackTypeSource.PacksUnlisted", "The content packs could not all be listed - their declared types are unknown" );
                vector<string> listDiskDomain;
                engine::EngineScopeUtil::getSubsystem<AssetPaths>().collectMountedDiskDomains( listDiskDomain );
                listPackRoot.insert( listPackRoot.end(), listDiskDomain.begin(), listDiskDomain.end() );
                listPackRoot.insert( listPackRoot.end(), listAddedPackRoot.begin(), listAddedPackRoot.end() );
                for ( const string& packRoot : listPackRoot )
                {
                    const expected<ContentPackManifest> manifest = ContentPackManifest::load( packRoot );
                    if ( manifest.has_value() == false )
                    {
                        if ( manifest.error().type() != Error::Type::NotFound ) // 매니페스트가 없는 팩은 선언한 데이터가 없다(붙인 디스크 도메인)
                            SW_LOG_ERROR_ID( "ContentPackTypeSource.ManifestInvalid", "%#", manifest.error() );
                        continue;
                    }
                    for ( const ContentPackEntry& entry : manifest->getEntries() )
                    {
                        IAssetTypeSource::Declaration declaration{ packRoot, entry._owner, entry._folderType }; // 파일 줄의 종류는 묻는 에셋의 접미사다(`tryGetDeclaration`)
                        if ( entry._guid.has_value() == false )
                        {
                            outListFolder.emplace_back( PathUtil::joinPath( PathRules::trimTrailingSlashes( packRoot ), entry._folder ), std::move( declaration ) );
                            continue;
                        }
                        // GUID 로 바로 가리키는 읽기(게임 설정의 guid: 칸)는 makeEntryID 를 지나지 않는다 — 팩 밖 에셋에는 종류를 주지 않아 그 읽기도 멈추게 한다.
                        const optional<string> assetID = AssetIndex::resolve( *entry._guid );
                        if ( assetID.has_value() && ContentPackManifestInternal::isInPack( packRoot, *assetID ) == false )
                        {
                            SW_LOG_ERROR_ID( "ContentPackTypeSource.AssetOutsidePack", "Pack '%#' lists asset '%#' that lies outside the pack - the line is ignored", packRoot, *assetID );
                            continue;
                        }
                        if ( outMapGUID.emplace( *entry._guid, std::move( declaration ) ).second == false )
                            SW_LOG_ERROR_ID( "ContentPackTypeSource.GUIDDeclaredTwice", "Pack '%#' declares asset %# that another pack already declares - the first stays", packRoot, entry._guid->toString() );
                    }
                }
            }

        private:
            mutable mutex                                                                 _mutex;
            mutable uint8 _bDirty                                                         SW_GUARDED_BY( _mutex );
            mutable unordered_map<AssetGUID, IAssetTypeSource::Declaration> _mapGUID      SW_GUARDED_BY( _mutex );
            mutable vector<pair<string, IAssetTypeSource::Declaration>> _listFolder       SW_GUARDED_BY( _mutex ); ///< 폴더 줄(폴더 id → 선언). 그 아래 파일이 그 종류다
            mutable uint64 _builtDiskDomainGeneration                                     SW_GUARDED_BY( _mutex ); ///< 표를 지을 때의 `AssetPaths::getDiskDomainGeneration`
            vector<string> _listAddedPackRoot                                             SW_GUARDED_BY( _mutex ); ///< 콘텐츠 팩 목록 밖에서 붙인 팩(모드)
            mutable unordered_map<string, shared_ptr<const ContentPackList>> _mapPackList SW_GUARDED_BY( _mutex ); ///< 게임 팩(소문자) → 읽어 둔 팩 목록(`findPackList`)
            mutable uint64 _packListEpoch                                                 SW_GUARDED_BY( _mutex ); ///< 목록을 버릴 때마다 오른다 — 읽는 사이 버려진 목록을 담지 않는다
            mutable uint64 _packListDiskDomainGeneration                                  SW_GUARDED_BY( _mutex ); ///< 목록이 기대는 `AssetPaths::getDiskDomainGeneration`
            vector<Subscription>                                                          _listWatch;              ///< 팩마다 매니페스트 감시(게임 스레드만 만진다)
        };
    } // namespace

    /** @brief 매니페스트도 에셋 종류다. 쿠킹하지 않고 팩에 그대로 담는다. */
    SW_ASSET_TYPE( ContentPackManifest, AssetTypeDesc{ "contentpack", ContentPackManifestInternal::kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( ContentPackManifestInternal::kArrAssetSuffix ) ), 0, {}, {} } );

    string ContentPackManifest::makeAssetID( string_view packRoot )
    {
        const string                             root{ PathRules::trimTrailingSlashes( packRoot ) };
        StringBuilder<constant::buffer::kMax512> path;
        path.appendFormat( "%#/%#%#", root, PathUtil::getFileNamePart( root ), kFileSuffix );
        return path.toString();
    }

    expected<ContentPackManifest> ContentPackManifest::parseText( string_view xmlText, string_view sourceName )
    {
        using Internal = ContentPackManifestInternal;
        XMLDocument document;
        if ( document.parse( xmlText, sourceName ) == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the pack manifest is not valid XML", sourceName } );
        const XMLNode root = document.getRoot( Internal::kRootName );
        if ( root.isValid() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the pack manifest has no <ContentPack> root", sourceName } );

        auto [head, bHeadRead] = XMLFields::readPropertiesAndReport<ContentPackParams>( root, sourceName, nullptr, &XMLFields::isChildReadByCaller );
        if ( bHeadRead == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the <ContentPack> root of the pack manifest takes only automationOnly=\"true|false\" and dlcAppID=\"<number>\"", sourceName } );
        ContentPackManifest manifest;
        manifest._bAutomationOnly = head._bAutomationOnly;
        manifest._dlcAppID        = head._dlcAppID;
        for ( const XMLNode child : root.children() )
        {
            if ( child.isElement() == false )
                continue;
            if ( child.isNamed( Internal::kDependsName ) )
            {
                auto [line, bRead] = XMLFields::readPropertiesAndReport<ContentPackDependency>( child, sourceName );
                if ( bRead == false || line._pack.empty() )
                    return unexpected( Error{ Error::Type::InvalidArgument, "a <Depends> line of the pack manifest needs pack=\"...\" and nothing else", sourceName } );
                if ( manifest.hasDependency( line._pack ) )
                    return unexpected( Error{ Error::Type::AlreadyExists, "the pack manifest lists one dependency twice", line._pack } );
                manifest._listDependency.push_back( std::move( line ) );
                continue;
            }
            if ( child.isNamed( Internal::kDataName ) == false )
                return unexpected( Error{ Error::Type::InvalidArgument, "the pack manifest has an element other than <Depends> and <Data>", child.getName() } );

            auto [line, bRead]     = XMLFields::readPropertiesAndReport<ContentPackDataParams>( child, sourceName );
            const bool bAssetLine  = line._asset.empty() == false && line._type.empty() && line._folder.empty();
            const bool bFolderLine = line._asset.empty() && line._type.empty() == false && line._folder.empty() == false;
            if ( bRead == false || bAssetLine == bFolderLine )
                return unexpected( Error{ Error::Type::InvalidArgument, "a <Data> line of the pack manifest is either asset=\"<guid>\" alone (its type is the suffix of that file) or type=\"...\" with folder=\"...\"", line._type } );
            ContentPackEntry entry;
            entry._folderType = std::move( line._type );
            entry._owner      = std::move( line._owner );
            if ( line._asset.empty() == false )
            {
                entry._guid = AssetGUID::tryParse( line._asset );
                if ( entry._guid.has_value() == false )
                    return unexpected( Error{ Error::Type::InvalidArgument, "an asset of the pack manifest is not a GUID (32 lowercase hex digits)", line._asset } );
            }
            else if ( Internal::isInPackFolder( line._folder ) == false )
            {
                return unexpected( Error{ Error::Type::InvalidArgument, "a folder of the pack manifest must stay inside the pack", line._folder } );
            }
            entry._folder = string{ PathRules::trimTrailingSlashes( PathUtil::normalizePath( line._folder ).str() ) };
            manifest._listEntry.push_back( std::move( entry ) );
        }
        return manifest;
    }

    expected<ContentPackManifest> ContentPackManifest::load( string_view packRoot )
    {
        const string assetID = makeAssetID( packRoot );
        string       text;
        if ( AssetIO::readTextAsset( AssetID{ assetID }, text ) == false )
            return unexpected( Error{ Error::Type::NotFound, "the pack has no readable manifest", assetID } );
        return parseText( text, assetID );
    }

    expected<void> ContentPackManifest::validateForPack( string_view packRoot ) const
    {
        if ( AssetPaths::isDLCPack( packRoot ) != ( _dlcAppID != 0 ) )
            return unexpected( Error{ Error::Type::InvalidArgument, "dlcAppID=\"<스토어 AppID>\" 는 DLC 팩(dlc/<이름>)의 매니페스트에 꼭 적고 다른 팩에는 적지 않는다 - 없으면 사지 않은 플레이어에게도 붙는다(팩)", packRoot } );
        for ( const ContentPackDependency& dependency : _listDependency )
        {
            if ( AssetPaths::isDLCPack( dependency._pack ) == false )
                continue;
            Error error{ Error::Type::InvalidArgument, "<Depends> 가 DLC 팩을 적었다 - 그 DLC 를 사지 않은 플레이어는 게임을 띄우지 못한다(팩, 의존)", packRoot };
            error.appendDetail( ", " ).appendDetail( dependency._pack );
            return unexpected( error );
        }
        return {};
    }

    expected<string> ContentPackManifest::resolveType( string_view packRoot, string_view type, string_view owner )
    {
        const expected<shared_ptr<const ContentPackList>> list = ContentPackList::loadCached( packRoot );
        if ( list.has_value() == false )
            return unexpected( list.error() );
        return ( *list )->resolveType( type, owner );
    }

    expected<string> ContentPackManifest::makeEntryID( string_view packRoot, const ContentPackEntry& entry, optional<string> guidAssetID )
    {
        if ( entry._guid.has_value() == false )
            return PathUtil::joinPath( PathRules::trimTrailingSlashes( packRoot ), entry._folder );
        if ( guidAssetID.has_value() == false )
        {
            Error error{ Error::Type::NotFound, "the asset of the pack manifest is not in the asset index (pack, owner, guid)", packRoot };
            error.appendDetail( ", " ).appendDetail( entry._owner ).appendDetail( ", " ).appendDetail( entry._guid->toString() );
            return unexpected( error );
        }
        if ( ContentPackManifestInternal::isInPack( packRoot, *guidAssetID ) == false )
        {
            Error error{ Error::Type::InvalidArgument, "a <Data> line of the pack manifest names an asset outside its pack - move the asset into the pack or the line to its pack (pack, owner, asset)", packRoot };
            error.appendDetail( ", " ).appendDetail( entry._owner ).appendDetail( ", " ).appendDetail( *guidAssetID );
            return unexpected( error );
        }
        return std::move( *guidAssetID );
    }

    string ContentPackManifest::makeAssetType( string_view assetID )
    {
        const string_view stem   = PathUtil::removeExtension( PathUtil::getFileNamePart( assetID ) );
        const string_view suffix = PathUtil::getExtension( stem );
        return string{ suffix.empty() ? stem : suffix.substr( 1 ) };
    }

    string ContentPackManifest::makeEntryType( const ContentPackEntry& entry, const optional<string>& guidAssetID )
    {
        if ( entry._guid.has_value() == false )
            return entry._folderType;
        return guidAssetID.has_value() ? makeAssetType( *guidAssetID ) : string{};
    }

    bool ContentPackManifest::hasDependency( string_view packRoot ) const
    {
        return ContainerUtil::containsIf( _listDependency, [packRoot]( const ContentPackDependency& dependency )
        { return ContentPackManifestInternal::isSamePackRoot( dependency._pack, packRoot ); } );
    }

    expected<ContentPackList> ContentPackList::load( string_view gamePackRoot )
    {
        vector<string> listDLCPackRoot;
        if ( ContentPackManifestInternal::isSamePackRoot( gamePackRoot, constant::path::kGamePack ) )
        {
            vector<string> listContentRoot;
            if ( ContentPackManifest::collectContentPackRoots( listContentRoot ) == false )
                return unexpected( Error{ Error::Type::NotFound, "쿠킹본을 읽는데 팩 매니저가 없어 게임에 붙은 DLC 팩을 모른다", gamePackRoot } );
            listDLCPackRoot = selectDLCPackRoots( listContentRoot );
        }
        return loadWith( gamePackRoot, listDLCPackRoot, []( string_view packRoot )
        { return ContentPackManifest::load( packRoot ); } );
    }

    vector<string> ContentPackList::selectDLCPackRoots( const vector<string>& listPackRoot )
    {
        vector<string> listDLCPackRoot;
        for ( const string& packRoot : listPackRoot )
        {
            if ( AssetPaths::isDLCPack( packRoot ) )
                listDLCPackRoot.push_back( packRoot );
        }
        VectorUtil::sort( listDLCPackRoot );
        return listDLCPackRoot;
    }

    bool ContentPackList::appendUnlisted( string_view packRoot, bool bAutomationOnly, vector<PackLoadState>& inoutListState )
    {
        const string root{ PathRules::trimTrailingSlashes( packRoot ) };
        if ( root.empty() || contains( root ) )
            return false;
        Entry& entry    = _listPack.emplace_back();
        entry._packRoot = root;
        inoutListState.push_back( PackLoadState{ bAutomationOnly, false } );
        return true;
    }

    expected<void> ContentPackList::finishLoad( const vector<PackLoadState>& listState )
    {
        for ( size_t packIndex = 0; packIndex < _listPack.size(); ++packIndex )
        {
            if ( listState[packIndex]._bMissing )
                continue;
            const expected<void> valid = _listPack[packIndex]._manifest.validateForPack( _listPack[packIndex]._packRoot );
            if ( valid.has_value() == false )
                return unexpected( valid.error() );
            const uint32 dlcAppID = _listPack[packIndex]._manifest.getDLCAppID();
            for ( size_t earlierIndex = 0; dlcAppID != 0 && earlierIndex < packIndex; ++earlierIndex )
            {
                if ( _listPack[earlierIndex]._manifest.getDLCAppID() != dlcAppID )
                    continue;
                Error error{ Error::Type::AlreadyExists, "두 DLC 팩이 같은 dlcAppID 를 적었다 - 하나를 사면 둘 다 붙는다(팩, 팩)", _listPack[earlierIndex]._packRoot };
                error.appendDetail( ", " ).appendDetail( _listPack[packIndex]._packRoot );
                return unexpected( error );
            }
            for ( const ContentPackDependency& dependency : _listPack[packIndex]._manifest.getDependencies() )
            {
                const string root{ PathRules::trimTrailingSlashes( dependency._pack ) };
                for ( size_t targetIndex = 0; targetIndex < _listPack.size(); ++targetIndex )
                {
                    if ( ContentPackManifestInternal::isSamePackRoot( _listPack[targetIndex]._packRoot, root ) == false )
                        continue;
                    if ( listState[targetIndex]._bMissing && dependency._bAutomationOnly == false )
                        return unexpected( Error{ Error::Type::NotFound, "the pack has no readable manifest", root } ); // 다른 줄이 자동화 전용으로 적었어도 이 줄은 그 팩이 꼭 있어야 한다
                    const bool bTargetAutomationOnly = listState[targetIndex]._bMissing || _listPack[targetIndex]._manifest.isAutomationOnly();
                    if ( bTargetAutomationOnly != dependency._bAutomationOnly )
                    {
                        Error error{ Error::Type::InvalidArgument, "a <Depends automationOnly> line must match the automationOnly of that pack's manifest (pack, dependency)", _listPack[packIndex]._packRoot };
                        error.appendDetail( ", " ).appendDetail( root );
                        return unexpected( error );
                    }
                }
            }
        }
        vector<Entry> listKept;
        for ( size_t packIndex = 0; packIndex < _listPack.size(); ++packIndex )
        {
            if ( listState[packIndex]._bMissing == false )
                listKept.push_back( std::move( _listPack[packIndex] ) );
        }
        _listPack = std::move( listKept );
        return {};
    }

    bool ContentPackList::isSharedPack( string_view packRoot )
    {
        return ContainerUtil::containsIf( constant::path::kArrSharedPack, [packRoot]( const utf8* pShared )
        { return ContentPackManifestInternal::isSamePackRoot( packRoot, pShared ); } );
    }

    bool ContentPackList::contains( string_view packRoot ) const
    {
        return ContainerUtil::containsIf( _listPack, [packRoot]( const Entry& pack )
        { return ContentPackManifestInternal::isSamePackRoot( pack._packRoot, packRoot ); } );
    }

    expected<ContentPackList::TypeMatch> ContentPackList::findType( string_view type, string_view owner, const ResolveAssetDelegate& resolveAsset ) const
    {
        const auto makeError = [&]( Error::Type errorType, const utf8* pMessage )
        {
            Error error{ errorType, pMessage, getGamePackRoot() };
            error.appendDetail( ", " ).appendDetail( type ).appendDetail( ", " ).appendDetail( owner );
            return unexpected( error );
        };
        optional<TypeMatch> shared;
        optional<TypeMatch> owned;
        bool                bTypeUnknown = false;
        for ( const Entry& pack : _listPack )
        {
            for ( const ContentPackEntry& entry : pack._manifest.getEntries() )
            {
                if ( entry._owner.empty() == false && entry._owner != owner )
                    continue;
                const string entryType = ContentPackManifest::makeEntryType( entry, entry._guid.has_value() ? resolveAsset( *entry._guid ) : optional<string>{} );
                bTypeUnknown           = bTypeUnknown || entryType.empty();
                if ( entryType != type )
                    continue;
                optional<TypeMatch>& match = entry._owner.empty() ? shared : owned;
                if ( match.has_value() )
                    return makeError( Error::Type::AlreadyExists, "the packs of the game list the same type twice for the same owner - keep one (game pack, type, owner)" );
                (void)match.emplace( TypeMatch{ &pack._packRoot, &entry } );
            }
        }
        if ( owned.has_value() ) // 묶음 전용 줄이 공용 줄을 대신한다 — 미니게임 하나를 더할 때 공용 줄을 쓰던 다른 미니게임의 줄을 고치지 않는다
            return *owned;
        if ( shared.has_value() )
            return *shared;
        if ( bTypeUnknown )
            return makeError( Error::Type::NotFound, "no pack manifest of the game lists the type, and a line names an asset that is not in the asset index - its type is unknown (game pack, type, owner)" );
        return makeError( Error::Type::NotFound, "no pack manifest of the game lists the type (game pack, type, owner)" );
    }

    expected<string> ContentPackList::resolveType( string_view type, string_view owner ) const
    {
        const expected<TypeMatch> match = findType( type, owner, SW_DELEGATE_FUNCTION( ResolveAssetDelegate, &AssetIndex::resolve ) );
        if ( match.has_value() == false )
            return unexpected( match.error() );
        return ContentPackManifestInternal::resolveEntry( *match->_pPackRoot, *match->_pEntry );
    }

    expected<vector<string>> ContentPackList::resolveTypeInEveryPack( string_view type ) const
    {
        vector<string> listAssetID;
        for ( const Entry& pack : _listPack )
        {
            for ( const ContentPackEntry& entry : pack._manifest.getEntries() )
            {
                const optional<string> guidAssetID = entry._guid.and_then( AssetIndex::resolve );
                const string           entryType   = ContentPackManifest::makeEntryType( entry, guidAssetID );
                // 소스 콘텐츠의 색인에는 모든 에셋이 있다 — 없는 GUID 는 끊어진 줄이고, 건너뛰면 그 팩의 파일이 조용히 빠진다. 쿠킹본의 끊어진 줄은 쿠커가 막았다.
                const bool bBroken = entryType.empty() && AssetIO::getContentSource() == ContentSource::Source;
                if ( bBroken == false && entryType != type )
                    continue;
                if ( bBroken == false && entry._owner.empty() == false )
                {
                    Error error{ Error::Type::InvalidArgument, "the type is one file per pack - its <Data> line takes no owner (pack, type, owner)", pack._packRoot };
                    error.appendDetail( ", " ).appendDetail( type ).appendDetail( ", " ).appendDetail( entry._owner );
                    return unexpected( error );
                }
                expected<string> assetID = ContentPackManifest::makeEntryID( pack._packRoot, entry, guidAssetID );
                if ( assetID.has_value() == false )
                    return unexpected( assetID.error() );
                listAssetID.push_back( std::move( *assetID ) );
            }
        }
        return listAssetID;
    }

    bool ContentPackManifest::collectContentPackRoots( vector<string>& outListPackRoot )
    {
        outListPackRoot.clear();
        if ( AssetIO::getContentSource() == ContentSource::Cooked )
        {
            const PackManager* const pPacks = engine::EngineScopeUtil::findSubsystem<PackManager>();
            if ( pPacks == nullptr )
                return false;
            outListPackRoot = pPacks->getMountedDomainsByPriority();
            return true;
        }
        outListPackRoot.assign( std::begin( constant::path::kArrSharedPack ), std::end( constant::path::kArrSharedPack ) );
        for ( string& domain : AssetPaths::collectProjectDomains( engine::EngineScopeUtil::getSubsystem<AssetPaths>().getRootFolderPath() ) )
        {
            outListPackRoot.push_back( std::move( domain ) );
        }
        return true;
    }

    /**
     * @class ContentPackTypeSourceSubsystem
     * @brief 매니페스트 종류 칸(`IAssetTypeSource`)을 든 엔진 서비스입니다. 공장이 칸에 건다 — 콘텐츠 층의 종류 판정이 이 층을 include 하지 않고 찾는다.
     * @details 칸을 가진 형식은 외부 연결이어야 해서 이름 없는 이름공간 밖에 둔다(칸이 형식의 정적 멤버다, 다른 .cpp 의 칸 서브시스템도 같다). 안에 두면 decltype 에서만 쓰는 숨은 friend `getSubsystemSlotTraits` 를 clang 이 -Wunneeded-internal-declaration 으로 알린다.
     */
    class ContentPackTypeSourceSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "ContentPackTypeSource", MemoryTag::Asset );

        SubsystemInitResult initializeSubsystem() override
        {
            _typeSource.invalidate(); // 감시 창구가 먼저 섰으면 여기서 매니페스트 감시를 건다(색인을 다시 지을 때도 다시 건다)
            return SubsystemInitResult::Succeeded;
        }

        IAssetTypeSource&            getTypeSource() { return _typeSource; }
        const ContentPackTypeSource& getPackTypeSource() const { return _typeSource; }

    private:
        ContentPackTypeSource _typeSource;

        SW_SUBSYSTEM_SLOT( ContentPackTypeSourceSubsystem, Required, HostOnly );
    };

    expected<shared_ptr<const ContentPackList>> ContentPackList::loadCached( string_view gamePackRoot )
    {
        // 칸이 서기 전(기동 앞 단계) · 칸이 없는 실행은 들고 있는 목록이 없다 — 그때는 바로 읽는다. 결과는 같고 읽는 횟수만 다르다.
        const ContentPackTypeSourceSubsystem* const pSource = engine::EngineScopeUtil::findSubsystem<ContentPackTypeSourceSubsystem>();
        if ( pSource != nullptr )
            return pSource->getPackTypeSource().findPackList( gamePackRoot );
        expected<ContentPackList> list = load( gamePackRoot );
        if ( list.has_value() == false )
            return unexpected( list.error() );
        return shared_ptr<const ContentPackList>{ sw::make_shared<ContentPackList>( std::move( *list ) ) };
    }

    // 팩 매니페스트 종류 칸 — 종류 판정(`AssetTypeRegistry::collectPathMatches` · `AssetRefBase`)이 묻는다.
    SW_ENGINE_SUBSYSTEM( ContentPackTypeSourceSubsystem, Shared, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        ContentPackTypeSourceSubsystem& owner = scope.emplaceSubsystem<ContentPackTypeSourceSubsystem>();
        (void)scope.exposeMember( owner, owner.getTypeSource() ); // 새 범위라 겹치지 않는다
    } );

    // 위 공장이 건 종류 칸이다(`IAssetTypeSource.h`).
    SW_ENGINE_SUBSYSTEM_SLOT( IAssetTypeSource ); // 게임 쪽 같은 팩 종류 찾기(`GamePackDataUtil::tryMakeSiblingTypePath`)도 묻는다
} // namespace sw

#include "ContentPackManifest.cpp.gen.inl"
