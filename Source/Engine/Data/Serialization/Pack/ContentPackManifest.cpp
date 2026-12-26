#include "pch.h"

#include "Engine/Data/Serialization/Pack/ContentPackManifest.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Delegate/Subscription.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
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
                return ContentPackManifest::makeEntryID( packRoot, entry, entry._guid.has_value() ? AssetIndex::resolve( *entry._guid ) : nullopt );
            }
        };
    } // namespace

    /** @brief 매니페스트도 에셋 종류다. 쿠킹하지 않고 팩에 그대로 담는다. */
    SW_ASSET_TYPE( ContentPackManifest, AssetTypeDesc{ "contentpack", ContentPackManifestInternal::kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( ContentPackManifestInternal::kArrAssetSuffix ) ), {}, 0, {} } );

    string ContentPackManifest::makeAssetID( string_view packRoot )
    {
        const string                             root = PathUtil::trimTrailingSlashes( packRoot );
        StringBuilder<constant::buffer::kMax512> path;
        path.appendFormat( "%#/%#%#", root, PathUtil::getFileNamePart( root ), kFileSuffix );
        return path.toString();
    }

    expected<ContentPackManifest> ContentPackManifest::parseText( string_view xmlText, string_view sourceName )
    {
        using Internal = ContentPackManifestInternal;
        XMLDocument document;
        if ( document.parse( xmlText, sourceName ) == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the pack manifest is not valid XML", sourceName } );
        const XMLNode root = document.getRoot( Internal::kRootName );
        if ( root.isValid() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the pack manifest has no <ContentPack> root", sourceName } );

        auto [head, bHeadRead] = XMLFields::readPropertiesAndReport<ContentPackParams>( root, sourceName );
        if ( bHeadRead == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the <ContentPack> root of the pack manifest takes only automationOnly=\"true|false\" and dlcAppID=\"<number>\"", sourceName } );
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
                    return unexpected( Error{ ErrorKind::InvalidArgument, "a <Depends> line of the pack manifest needs pack=\"...\" and nothing else", sourceName } );
                if ( manifest.hasDependency( line._pack ) )
                    return unexpected( Error{ ErrorKind::AlreadyExists, "the pack manifest lists one dependency twice", line._pack } );
                manifest._listDependency.push_back( std::move( line ) );
                continue;
            }
            if ( child.isNamed( Internal::kDataName ) == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "the pack manifest has an element other than <Depends> and <Data>", child.getName() } );

            auto [line, bRead] = XMLFields::readPropertiesAndReport<ContentPackDataParams>( child, sourceName );
            const bool bNoKind = bRead == false || line._kind.empty();
            if ( bNoKind || line._asset.empty() == line._folder.empty() )
                return unexpected( Error{ ErrorKind::InvalidArgument, "a <Data> line of the pack manifest needs kind=\"...\" and exactly one of asset=\"<guid>\" or folder=\"...\"", line._kind } );
            if ( manifest.findEntry( line._kind, line._owner ) != nullptr )
            {
                Error error{ ErrorKind::AlreadyExists, "the pack manifest lists one kind twice for the same owner (kind, owner)", line._kind };
                error.appendDetail( ", " ).appendDetail( line._owner );
                return unexpected( error );
            }
            ContentPackEntry entry;
            entry._kind  = std::move( line._kind );
            entry._owner = std::move( line._owner );
            if ( line._asset.empty() == false )
            {
                entry._guid = AssetGUID::tryParse( line._asset );
                if ( entry._guid.has_value() == false )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "an asset of the pack manifest is not a GUID (32 lowercase hex digits)", line._asset } );
            }
            else if ( Internal::isInPackFolder( line._folder ) == false )
            {
                return unexpected( Error{ ErrorKind::InvalidArgument, "a folder of the pack manifest must stay inside the pack", line._folder } );
            }
            entry._folder = PathUtil::trimTrailingSlashes( PathUtil::normalizePath( line._folder ).str() );
            manifest._listEntry.push_back( std::move( entry ) );
        }
        return manifest;
    }

    expected<ContentPackManifest> ContentPackManifest::load( string_view packRoot )
    {
        const string assetID = makeAssetID( packRoot );
        string       text;
        if ( AssetIO::readTextAsset( AssetID{ assetID }, text ) == false )
            return unexpected( Error{ ErrorKind::NotFound, "the pack has no readable manifest", assetID } );
        return parseText( text, assetID );
    }

    expected<void> ContentPackManifest::validateForPack( string_view packRoot ) const
    {
        if ( AssetPaths::isDLCPack( packRoot ) != ( _dlcAppID != 0 ) )
            return unexpected( Error{ ErrorKind::InvalidArgument, "dlcAppID=\"<스토어 AppID>\" 는 DLC 팩(dlc/<이름>)의 매니페스트에 꼭 적고 다른 팩에는 적지 않는다 - 없으면 사지 않은 플레이어에게도 붙는다(팩)", packRoot } );
        for ( const ContentPackDependency& dependency : _listDependency )
        {
            if ( AssetPaths::isDLCPack( dependency._pack ) == false )
                continue;
            Error error{ ErrorKind::InvalidArgument, "<Depends> 가 DLC 팩을 적었다 - 그 DLC 를 사지 않은 플레이어는 게임을 띄우지 못한다(팩, 의존)", packRoot };
            error.appendDetail( ", " ).appendDetail( dependency._pack );
            return unexpected( error );
        }
        return {};
    }

    expected<string> ContentPackManifest::resolveType( string_view packRoot, string_view kind, string_view owner )
    {
        const expected<shared_ptr<const ContentPackList>> list = ContentPackList::loadCached( packRoot );
        if ( list.has_value() == false )
            return unexpected( list.error() );
        return ( *list )->resolveType( kind, owner );
    }

    expected<string> ContentPackManifest::makeEntryID( string_view packRoot, const ContentPackEntry& entry, optional<string> guidAssetID )
    {
        if ( entry._guid.has_value() == false )
            return PathUtil::joinPath( PathUtil::trimTrailingSlashes( packRoot ), entry._folder );
        if ( guidAssetID.has_value() == false )
        {
            Error error{ ErrorKind::NotFound, "the asset of the pack manifest is not in the asset index (pack, kind, guid)", packRoot };
            error.appendDetail( ", " ).appendDetail( entry._kind ).appendDetail( ", " ).appendDetail( entry._guid->toString() );
            return unexpected( error );
        }
        if ( isInPack( packRoot, *guidAssetID ) == false )
        {
            Error error{ ErrorKind::InvalidArgument, "a <Data> line of the pack manifest names an asset outside its pack - move the asset into the pack or the line to its pack (pack, kind, asset)", packRoot };
            error.appendDetail( ", " ).appendDetail( entry._kind ).appendDetail( ", " ).appendDetail( *guidAssetID );
            return unexpected( error );
        }
        return std::move( *guidAssetID );
    }

    bool ContentPackManifest::isInPack( string_view packRoot, string_view assetID )
    {
        return PathUtil::isPathUnderRoot( PathUtil::trimTrailingSlashes( packRoot ), assetID, RootInclusion::ExcludeRoot );
    }

    const ContentPackEntry* ContentPackManifest::findEntry( string_view kind, string_view owner ) const
    {
        for ( const ContentPackEntry& entry : _listEntry )
        {
            if ( entry._kind == kind && entry._owner == owner )
                return &entry;
        }
        return nullptr;
    }

    bool ContentPackManifest::hasDependency( string_view packRoot ) const
    {
        return ContainerUtil::containsIf( _listDependency, [packRoot]( const ContentPackDependency& dependency )
        { return isSamePackRoot( dependency._pack, packRoot ); } );
    }

    bool ContentPackManifest::isSamePackRoot( string_view left, string_view right )
    {
        return StringUtil::equals( PathUtil::trimTrailingSlashes( left ), PathUtil::trimTrailingSlashes( right ), TextCase::IgnoreCase );
    }

    expected<ContentPackList> ContentPackList::load( string_view gamePackRoot )
    {
        vector<string> listDLCPackRoot;
        if ( ContentPackManifest::isSamePackRoot( gamePackRoot, constant::path::kGamePack ) )
        {
            vector<string> listContentRoot;
            if ( ContentPackManifest::collectContentPackRoots( listContentRoot ) == false )
                return unexpected( Error{ ErrorKind::NotFound, "쿠킹본을 읽는데 팩 매니저가 없어 게임에 붙은 DLC 팩을 모른다", gamePackRoot } );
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
        const string root = PathUtil::trimTrailingSlashes( packRoot );
        if ( root.empty() || contains( root ) )
            return false;
        ContentPackListEntry& entry = _listPack.emplace_back();
        entry._packRoot             = root;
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
                Error error{ ErrorKind::AlreadyExists, "두 DLC 팩이 같은 dlcAppID 를 적었다 - 하나를 사면 둘 다 붙는다(팩, 팩)", _listPack[earlierIndex]._packRoot };
                error.appendDetail( ", " ).appendDetail( _listPack[packIndex]._packRoot );
                return unexpected( error );
            }
            for ( const ContentPackDependency& dependency : _listPack[packIndex]._manifest.getDependencies() )
            {
                const string root = PathUtil::trimTrailingSlashes( dependency._pack );
                for ( size_t targetIndex = 0; targetIndex < _listPack.size(); ++targetIndex )
                {
                    if ( ContentPackManifest::isSamePackRoot( _listPack[targetIndex]._packRoot, root ) == false )
                        continue;
                    if ( listState[targetIndex]._bMissing && dependency._bAutomationOnly == false )
                        return unexpected( Error{ ErrorKind::NotFound, "the pack has no readable manifest", root } ); // 다른 줄이 자동화 전용으로 적었어도 이 줄은 그 팩이 꼭 있어야 한다
                    const bool bTargetAutomationOnly = listState[targetIndex]._bMissing || _listPack[targetIndex]._manifest.isAutomationOnly();
                    if ( bTargetAutomationOnly != dependency._bAutomationOnly )
                    {
                        Error error{ ErrorKind::InvalidArgument, "a <Depends automationOnly> line must match the automationOnly of that pack's manifest (pack, dependency)", _listPack[packIndex]._packRoot };
                        error.appendDetail( ", " ).appendDetail( root );
                        return unexpected( error );
                    }
                }
            }
        }
        vector<ContentPackListEntry> listKept;
        for ( size_t packIndex = 0; packIndex < _listPack.size(); ++packIndex )
        {
            if ( listState[packIndex]._bMissing == false )
                listKept.push_back( std::move( _listPack[packIndex] ) );
        }
        _listPack = std::move( listKept );
        return {};
    }

    vector<string> ContentPackList::collectPackRoots() const
    {
        vector<string> listPackRoot;
        listPackRoot.reserve( _listPack.size() );
        for ( const ContentPackListEntry& pack : _listPack )
        {
            listPackRoot.push_back( pack._packRoot );
        }
        return listPackRoot;
    }

    vector<string> ContentPackList::collectGameOwnedPackRoots() const
    {
        vector<string> listPackRoot;
        for ( const ContentPackListEntry& pack : _listPack )
        {
            if ( isSharedPack( pack._packRoot ) == false )
                listPackRoot.push_back( pack._packRoot );
        }
        return listPackRoot;
    }

    bool ContentPackList::isSharedPack( string_view packRoot )
    {
        return ContainerUtil::containsIf( constant::path::kArrSharedPack, [packRoot]( const utf8* pShared )
        { return ContentPackManifest::isSamePackRoot( packRoot, pShared ); } );
    }

    bool ContentPackList::contains( string_view packRoot ) const
    {
        return ContainerUtil::containsIf( _listPack, [packRoot]( const ContentPackListEntry& pack )
        { return ContentPackManifest::isSamePackRoot( pack._packRoot, packRoot ); } );
    }

    expected<ContentPackKindMatch> ContentPackList::findKind( string_view kind, string_view owner ) const
    {
        const auto makeError = [&]( ErrorKind errorKind, const utf8* pMessage )
        {
            Error error{ errorKind, pMessage, getGamePackRoot() };
            error.appendDetail( ", " ).appendDetail( kind ).appendDetail( ", " ).appendDetail( owner );
            return unexpected( error );
        };
        optional<ContentPackKindMatch> shared;
        optional<ContentPackKindMatch> owned;
        for ( const ContentPackListEntry& pack : _listPack )
        {
            const ContentPackEntry* const pShared      = pack._manifest.findEntry( kind, {} );
            const ContentPackEntry* const pOwned       = owner.empty() ? nullptr : pack._manifest.findEntry( kind, owner );
            const bool                    bSharedTwice = pShared != nullptr && shared.has_value();
            const bool                    bOwnedTwice  = pOwned != nullptr && owned.has_value();
            if ( bSharedTwice || bOwnedTwice )
                return makeError( ErrorKind::AlreadyExists, "two packs of the game list the same kind for the same owner - keep one (game pack, kind, owner)" );
            if ( pShared != nullptr )
                (void)shared.emplace( ContentPackKindMatch{ &pack._packRoot, pShared } );
            if ( pOwned != nullptr )
                (void)owned.emplace( ContentPackKindMatch{ &pack._packRoot, pOwned } );
        }
        if ( shared.has_value() && owned.has_value() )
            return makeError( ErrorKind::InvalidArgument, "the game's packs list the kind both for the whole pack and for the owner - keep one (game pack, kind, owner)" );
        if ( owned.has_value() )
            return *owned;
        if ( shared.has_value() )
            return *shared;
        return makeError( ErrorKind::NotFound, "no pack manifest of the game lists the kind (game pack, kind, owner)" );
    }

    expected<string> ContentPackList::resolveType( string_view kind, string_view owner ) const
    {
        const expected<ContentPackKindMatch> match = findKind( kind, owner );
        if ( match.has_value() == false )
            return unexpected( match.error() );
        return ContentPackManifestInternal::resolveEntry( *match->_pPackRoot, *match->_pEntry );
    }

    expected<vector<string>> ContentPackList::resolveTypeInEveryPack( string_view kind ) const
    {
        vector<string> listAssetID;
        for ( const ContentPackListEntry& pack : _listPack )
        {
            for ( const ContentPackEntry& entry : pack._manifest.getEntries() )
            {
                if ( entry._kind != kind )
                    continue;
                if ( entry._owner.empty() == false )
                {
                    Error error{ ErrorKind::InvalidArgument, "the kind is one file per pack - its <Data> line takes no owner (pack, kind, owner)", pack._packRoot };
                    error.appendDetail( ", " ).appendDetail( kind ).appendDetail( ", " ).appendDetail( entry._owner );
                    return unexpected( error );
                }
                expected<string> assetID = ContentPackManifestInternal::resolveEntry( pack._packRoot, entry );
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
            const PackManager* const pPacks = engine::findSubsystem<PackManager>();
            if ( pPacks == nullptr )
                return false;
            outListPackRoot = pPacks->getMountedDomainsByPriority();
            return true;
        }
        outListPackRoot.assign( std::begin( constant::path::kArrSharedPack ), std::end( constant::path::kArrSharedPack ) );
        for ( string& domain : AssetPaths::collectProjectDomains( engine::getSubsystem<AssetPaths>().getRootFolderPath() ) )
        {
            outListPackRoot.push_back( std::move( domain ) );
        }
        return true;
    }

    namespace
    {
        /**
         * @class ContentPackKindSource
         * @brief 콘텐츠 팩들의 매니페스트로 지은 표 하나(GUID → 종류 · 팩 · 소유, 폴더 줄)로 `IAssetTypeSource` 를 답합니다.
         * @details 표는 팩을 붙이고 뗄 때(`invalidate`) 더러워지고, 다음 판정이 한 번 다시 짓는다. 붙인 디스크 도메인(테스트 픽스처 · 도구)이 바뀌어도 다시 짓는다.
         *          판정은 에셋 참조를 풀 때마다 불리고 작업 스레드에서도 불리므로 표는 잠금 아래 둔다. 매니페스트 감시는 게임 스레드의 `invalidate` 만 건다.
         */
        class ContentPackKindSource final : public IAssetTypeSource
        {
        public:
            ContentPackKindSource()
                : _mutex{}
                , _mapGUID{}
                , _listFolder{}
                , _builtDiskDomainGeneration{ 0 }
                , _listAddedPackRoot{}
                , _mapPackList{}
                , _packListEpoch{ 0 }
                , _packListDiskDomainGeneration{ 0 }
                , _bDirty{ SW_TRUE }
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
                const uint64 generation = engine::getSubsystem<AssetPaths>().getDiskDomainGeneration();
                const string key        = StringUtil::toLower( PathRules::trimTrailingSlashes( gamePackRoot ) );
                uint64       epoch      = 0;
                {
                    ScopedLock<mutex> lock{ _mutex };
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
                ScopedLock<mutex>                 lock{ _mutex };
                if ( epoch == _packListEpoch )
                    _mapPackList.insert_or_assign( key, pList );
                return pList;
            }

            bool tryGetDeclaration( string_view assetID, AssetTypeDeclaration& outDeclaration ) const override
            {
                // 붙인 디스크 도메인(테스트 픽스처 · 도구)도 팩이다. 판정마다 목록을 복사하지 않고 세대만 견준다 — 바뀌었을 때만 목록을 읽어 다시 짓는다.
                const AssetPaths&         assetPaths = engine::getSubsystem<AssetPaths>();
                const uint64              generation = assetPaths.getDiskDomainGeneration();
                const optional<AssetGUID> guid       = AssetIndex::resolveGUID( assetID );
                ScopedLock<mutex>         lock{ _mutex };
                if ( _bDirty || generation != _builtDiskDomainGeneration )
                {
                    vector<string> listDiskDomain;
                    assetPaths.collectMountedDiskDomains( listDiskDomain );
                    rebuildLocked( listDiskDomain, generation );
                }
                if ( guid.has_value() )
                {
                    const auto found = _mapGUID.find( *guid );
                    if ( found != _mapGUID.end() )
                    {
                        outDeclaration = found->second;
                        return true;
                    }
                }
                for ( const pair<string, AssetTypeDeclaration>& folder : _listFolder )
                {
                    if ( PathUtil::isPathUnderRoot( folder.first, assetID, RootInclusion::ExcludeRoot ) )
                    {
                        outDeclaration = folder.second;
                        return true;
                    }
                }
                return false;
            }

            expected<string> resolveType( string_view packRoot, string_view kind, string_view owner ) const override { return ContentPackManifest::resolveType( packRoot, kind, owner ); }

            void invalidate() override
            {
                vector<string> listPackRoot;
                {
                    ScopedLock<mutex> lock{ _mutex };
                    _bDirty      = SW_TRUE;
                    listPackRoot = _listAddedPackRoot;
                    clearPackListsLocked( _packListDiskDomainGeneration );
                }
                // 매니페스트를 고치면 다시 짓는다(개발 구성 — 감시 창구가 없으면 걸지 않는다). 팩 목록이 바뀌었을 수 있어 감시를 모두 다시 건다.
                _listWatch.clear();
                IDirectoryWatcher* const pWatch = engine::findSubsystem<IDirectoryWatcher>();
                vector<string>           listContentPack;
                if ( pWatch == nullptr || ContentPackManifest::collectContentPackRoots( listContentPack ) == false )
                    return;
                listPackRoot.insert( listPackRoot.end(), listContentPack.begin(), listContentPack.end() );
                for ( const string& packRoot : listPackRoot )
                {
                    Subscription watch = pWatch->watchAssetFolder( packRoot, { string( ContentPackManifest::kFileSuffix ) }, SW_DELEGATE_METHOD( IDirectoryWatcher::ChangedDelegate, &ContentPackKindSource::markDirty, this ) );
                    if ( watch.isActive() )
                        _listWatch.push_back( std::move( watch ) );
                }
            }

            void addPackRoot( string_view packRoot ) override
            {
                ScopedLock<mutex> lock{ _mutex };
                VectorUtil::addUnique( _listAddedPackRoot, packRoot );
                _bDirty = SW_TRUE;
                clearPackListsLocked( _packListDiskDomainGeneration );
            }

            void removePackRoot( string_view packRoot ) override
            {
                ScopedLock<mutex> lock{ _mutex };
                (void)VectorUtil::removeIf( _listAddedPackRoot, [packRoot]( const string& added )
                { return added == packRoot; } );
                _bDirty = SW_TRUE;
                clearPackListsLocked( _packListDiskDomainGeneration );
            }

        private:
            void markDirty()
            {
                ScopedLock<mutex> lock{ _mutex };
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

            /** @brief 팩마다 매니페스트를 읽어 표를 다시 짓습니다(잠금 안). 매니페스트가 없는 팩은 선언한 것이 없다. 두 팩이 같은 GUID 를 선언하면 먼저 읽은 팩이 남고 오류다. */
            void rebuildLocked( const vector<string>& listDiskDomain, uint64 diskDomainGeneration ) const SW_REQUIRES_LOCK( _mutex )
            {
                _mapGUID.clear();
                _listFolder.clear();
                vector<string> listPackRoot;
                if ( ContentPackManifest::collectContentPackRoots( listPackRoot ) == false )
                    SW_LOG_ERROR_ID( "ContentPackKindSource.PacksUnlisted", "The content packs could not all be listed - their declared kinds are unknown" );
                listPackRoot.insert( listPackRoot.end(), listDiskDomain.begin(), listDiskDomain.end() );
                listPackRoot.insert( listPackRoot.end(), _listAddedPackRoot.begin(), _listAddedPackRoot.end() );
                for ( const string& packRoot : listPackRoot )
                {
                    const expected<ContentPackManifest> manifest = ContentPackManifest::load( packRoot );
                    if ( manifest.has_value() == false )
                    {
                        if ( manifest.error().kind() != ErrorKind::NotFound ) // 매니페스트가 없는 팩은 선언한 데이터가 없다(붙인 디스크 도메인)
                            SW_LOG_ERROR_ID( "ContentPackKindSource.ManifestInvalid", "%#", manifest.error() );
                        continue;
                    }
                    for ( const ContentPackEntry& entry : manifest->getEntries() )
                    {
                        AssetTypeDeclaration declaration{ packRoot, entry._owner, entry._kind };
                        if ( entry._guid.has_value() == false )
                        {
                            _listFolder.emplace_back( PathUtil::joinPath( PathUtil::trimTrailingSlashes( packRoot ), entry._folder ), std::move( declaration ) );
                            continue;
                        }
                        // GUID 로 바로 가리키는 읽기(게임 설정의 guid: 칸)는 makeEntryID 를 지나지 않는다 — 팩 밖 에셋에는 종류를 주지 않아 그 읽기도 멈추게 한다.
                        const optional<string> assetID = AssetIndex::resolve( *entry._guid );
                        if ( assetID.has_value() && ContentPackManifest::isInPack( packRoot, *assetID ) == false )
                        {
                            SW_LOG_ERROR_ID( "ContentPackKindSource.AssetOutsidePack", "Pack '%#' lists asset '%#' (kind '%#') that lies outside the pack - the line is ignored", packRoot, *assetID, entry._kind );
                            continue;
                        }
                        if ( _mapGUID.emplace( *entry._guid, std::move( declaration ) ).second == false )
                            SW_LOG_ERROR_ID( "ContentPackKindSource.GUIDDeclaredTwice", "Pack '%#' declares asset %# that another pack already declares - the first stays", packRoot, entry._guid->toString() );
                    }
                }
                _builtDiskDomainGeneration = diskDomainGeneration;
                _bDirty                    = SW_FALSE;
            }

        private:
            mutable mutex                                                                 _mutex;
            mutable unordered_map<AssetGUID, AssetTypeDeclaration> _mapGUID               SW_GUARDED_BY( _mutex );
            mutable vector<pair<string, AssetTypeDeclaration>> _listFolder                SW_GUARDED_BY( _mutex ); ///< 폴더 줄(폴더 id → 선언). 그 아래 파일이 그 종류다
            mutable uint64 _builtDiskDomainGeneration                                     SW_GUARDED_BY( _mutex ); ///< 표를 지을 때의 `AssetPaths::getDiskDomainGeneration`
            vector<string> _listAddedPackRoot                                             SW_GUARDED_BY( _mutex ); ///< 콘텐츠 팩 목록 밖에서 붙인 팩(모드)
            mutable unordered_map<string, shared_ptr<const ContentPackList>> _mapPackList SW_GUARDED_BY( _mutex ); ///< 게임 팩(소문자) → 읽어 둔 팩 목록(`findPackList`)
            mutable uint64 _packListEpoch                                                 SW_GUARDED_BY( _mutex ); ///< 목록을 버릴 때마다 오른다 — 읽는 사이 버려진 목록을 담지 않는다
            mutable uint64 _packListDiskDomainGeneration                                  SW_GUARDED_BY( _mutex ); ///< 목록이 기대는 `AssetPaths::getDiskDomainGeneration`
            mutable uint8 _bDirty                                                         SW_GUARDED_BY( _mutex );
            vector<Subscription>                                                          _listWatch; ///< 팩마다 매니페스트 감시(게임 스레드만 만진다)
        };
    } // namespace

    /**
     * @class ContentPackKindSourceSubsystem
     * @brief 매니페스트 종류 칸(`IAssetTypeSource`)을 든 엔진 서비스입니다. 공장이 칸에 건다 — 콘텐츠 층의 종류 판정이 이 층을 include 하지 않고 찾는다.
     * @details 칸을 가진 형식은 외부 연결이어야 해서 이름 없는 이름공간 밖에 둔다(칸이 형식의 정적 멤버다, 다른 .cpp 의 칸 서브시스템도 같다). 안에 두면 decltype 에서만 쓰는 숨은 friend `getSubsystemSlotTraits` 를 clang 이 -Wunneeded-internal-declaration 으로 알린다.
     */
    class ContentPackKindSourceSubsystem final : public Subsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "ContentPackKindSource", MemoryTag::Asset );

        SubsystemInitResult initializeSubsystem() override
        {
            _kindSource.invalidate(); // 감시 창구가 먼저 섰으면 여기서 매니페스트 감시를 건다(색인을 다시 지을 때도 다시 건다)
            return SubsystemInitResult::Succeeded;
        }

        IAssetTypeSource&            getKindSource() { return _kindSource; }
        const ContentPackKindSource& getPackKindSource() const { return _kindSource; }

    private:
        ContentPackKindSource _kindSource;

        SW_SUBSYSTEM_SLOT( ContentPackKindSourceSubsystem, Required, HostOnly );
    };

    expected<shared_ptr<const ContentPackList>> ContentPackList::loadCached( string_view gamePackRoot )
    {
        // 칸이 서기 전(기동 앞 단계) · 칸이 없는 실행은 들고 있는 목록이 없다 — 그때는 바로 읽는다. 결과는 같고 읽는 횟수만 다르다.
        const ContentPackKindSourceSubsystem* const pSource = engine::findSubsystem<ContentPackKindSourceSubsystem>();
        if ( pSource != nullptr )
            return pSource->getPackKindSource().findPackList( gamePackRoot );
        expected<ContentPackList> list = load( gamePackRoot );
        if ( list.has_value() == false )
            return unexpected( list.error() );
        return shared_ptr<const ContentPackList>{ sw::make_shared<ContentPackList>( std::move( *list ) ) };
    }

    // 팩 매니페스트 종류 칸 — 종류 판정(`AssetTypeRegistry::collectPathMatches` · `AssetRefBase`)이 묻는다.
    SW_ENGINE_SUBSYSTEM_SLOT( ContentPackKindSourceSubsystem );
    SW_ENGINE_SUBSYSTEM( ContentPackKindSourceSubsystem, Shared, []( engine::ScopedEngineSubsystemFactory& scope, engine::EngineSubsystemFactoryContext& /*build*/ )
    {
        ContentPackKindSourceSubsystem& owner = scope.emplaceSubsystem<ContentPackKindSourceSubsystem>();
        (void)scope.exposeMember( owner, owner.getKindSource() ); // 새 범위라 겹치지 않는다
    } );

    // 위 공장이 건 종류 칸이다(`IAssetTypeSource.h`).
    SW_ENGINE_SUBSYSTEM_SLOT( IAssetTypeSource ); // 게임 쪽 같은 팩 종류 찾기(`GamePackDataUtil::tryMakeSiblingKindPath`)도 묻는다
} // namespace sw
