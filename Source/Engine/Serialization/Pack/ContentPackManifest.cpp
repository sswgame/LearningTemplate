#include "pch.h"

#include "Engine/Serialization/Pack/ContentPackManifest.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Concurrency/ScopedLock.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/unordered_map.h"
#include "Core/Delegate/Subscription.h"
#include "Core/File/PathText.h"
#include "Core/Log/Logger.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetTypeRegistrar.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Content/IAssetKindSource.h"
#include "Engine/Content/IContentFolderWatch.h"
#include "Engine/Content/Pack/PackManager.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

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
            static bool isInPackFolder( string_view folder ) { return folder.empty() == false && PathText::isAbsolutePath( folder ) == false && PathText::hasParentComponent( folder ) == false; }
        };
    } // namespace

    /** @brief 매니페스트도 에셋 종류다. 쿠킹하지 않고 팩에 그대로 담는다. */
    SW_ASSET_TYPE( ContentPackManifest, AssetTypeDef{ "contentpack", ContentPackManifestInternal::kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( ContentPackManifestInternal::kArrAssetSuffix ) ), {}, 0, {} } );

    string ContentPackManifest::makeAssetID( string_view packRoot )
    {
        const string                             root = PathText::trimTrailingSlashes( packRoot );
        StringBuilder<constant::buffer::kMax512> path;
        path.appendFormat( "%#/%#%#", root, PathText::getFileNamePart( root ), kFileSuffix );
        return string( path.view() );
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
            return unexpected( Error{ ErrorKind::InvalidArgument, "the <ContentPack> root of the pack manifest takes only automationOnly=\"true|false\" and mountPriority=\"<number>\"", sourceName } );
        if ( head._mountPriority < 0 )
            return unexpected( Error{ ErrorKind::InvalidArgument, "the mountPriority of the pack manifest is negative", sourceName } );
        ContentPackManifest manifest;
        manifest._bAutomationOnly = head._bAutomationOnly;
        manifest._mountPriority   = head._mountPriority;
        for ( XMLNode child = root.findChild(); child.isValid(); child = child.findNextSibling() )
        {
            if ( child.isElement() == false )
                continue;
            if ( child.isNamed( Internal::kDependsName ) )
            {
                auto [line, bRead] = XMLFields::readPropertiesAndReport<ContentPackDependsParams>( child, sourceName );
                if ( bRead == false || line._pack.empty() )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "a <Depends> line of the pack manifest needs pack=\"...\" and nothing else", sourceName } );
                if ( manifest.hasDependency( line._pack ) )
                    return unexpected( Error{ ErrorKind::AlreadyExists, "the pack manifest lists one dependency twice", line._pack } );
                manifest._listDependency.push_back( ContentPackDependency{ std::move( line._pack ), line._bAutomationOnly } );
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
            entry._folder = PathText::trimTrailingSlashes( PathText::normalizePath( line._folder ).str() );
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

    expected<string> ContentPackManifest::resolveKind( string_view packRoot, string_view kind, string_view owner )
    {
        const expected<shared_ptr<const ContentPackList>> list = ContentPackList::loadCached( packRoot );
        if ( list.has_value() == false )
            return unexpected( list.error() );
        return ( *list )->resolveKind( kind, owner );
    }

    expected<string> ContentPackManifest::makeEntryID( string_view packRoot, const ContentPackEntry& entry, optional<string> guidAssetID )
    {
        if ( entry._guid.has_value() == false )
            return PathText::joinPath( PathText::trimTrailingSlashes( packRoot ), entry._folder );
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
        return PathText::isPathUnderRoot( PathText::trimTrailingSlashes( packRoot ), assetID, RootInclusion::ExcludeRoot );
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
        const string root = PathText::trimTrailingSlashes( packRoot );
        for ( const ContentPackDependency& dependency : _listDependency )
        {
            if ( StringUtil::equals( PathText::trimTrailingSlashes( dependency._pack ), root, TextCase::IgnoreCase ) )
                return true;
        }
        return false;
    }

} // namespace sw

namespace sw
{
    expected<ContentPackList> ContentPackList::load( string_view gamePackRoot )
    {
        return loadWith( gamePackRoot, []( string_view packRoot )
        { return ContentPackManifest::load( packRoot ); } );
    }

    bool ContentPackList::appendUnlisted( string_view packRoot, bool bAutomationOnly )
    {
        const string root = PathText::trimTrailingSlashes( packRoot );
        if ( root.empty() || contains( root ) )
            return false;
        ContentPackListEntry& entry = _listPack.emplace_back();
        entry._packRoot             = root;
        _listAutomationOnly.push_back( bAutomationOnly ? uint8{ 1 } : uint8{ 0 } );
        _listMissing.push_back( 0 );
        return true;
    }

    expected<void> ContentPackList::finishLoad()
    {
        for ( size_t packIndex = 0; packIndex < _listPack.size(); ++packIndex )
        {
            if ( _listMissing[packIndex] != 0 )
                continue;
            for ( const ContentPackDependency& dependency : _listPack[packIndex]._manifest.getDependencies() )
            {
                const string root = PathText::trimTrailingSlashes( dependency._pack );
                for ( size_t targetIndex = 0; targetIndex < _listPack.size(); ++targetIndex )
                {
                    if ( StringUtil::equals( _listPack[targetIndex]._packRoot, root, TextCase::IgnoreCase ) == false )
                        continue;
                    if ( _listMissing[targetIndex] != 0 && dependency._bAutomationOnly == false )
                        return unexpected( Error{ ErrorKind::NotFound, "the pack has no readable manifest", root } ); // 다른 줄이 자동화 전용으로 적었어도 이 줄은 그 팩이 꼭 있어야 한다
                    const bool bTargetAutomationOnly = _listMissing[targetIndex] != 0 || _listPack[targetIndex]._manifest.isAutomationOnly();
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
            if ( _listMissing[packIndex] == 0 )
                listKept.push_back( std::move( _listPack[packIndex] ) );
        }
        _listPack = std::move( listKept );
        _listAutomationOnly.clear();
        _listMissing.clear();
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
        const string root = PathText::trimTrailingSlashes( packRoot );
        for ( const utf8* pShared : constant::path::kArrSharedPack )
        {
            if ( StringUtil::equals( root, pShared, TextCase::IgnoreCase ) )
                return true;
        }
        return false;
    }

    bool ContentPackList::contains( string_view packRoot ) const
    {
        const string root = PathText::trimTrailingSlashes( packRoot );
        for ( const ContentPackListEntry& pack : _listPack )
        {
            if ( StringUtil::equals( pack._packRoot, root, TextCase::IgnoreCase ) )
                return true;
        }
        return false;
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

    expected<string> ContentPackList::resolveKind( string_view kind, string_view owner ) const
    {
        const expected<ContentPackKindMatch> match = findKind( kind, owner );
        if ( match.has_value() == false )
            return unexpected( match.error() );
        const ContentPackEntry& entry = *match->_pEntry;
        return ContentPackManifest::makeEntryID( *match->_pPackRoot, entry, entry._guid.has_value() ? AssetIndex::resolve( *entry._guid ) : nullopt );
    }

    void ContentPackList::collectOwners( string_view kind, vector<string>& outListOwner ) const
    {
        outListOwner.clear();
        for ( const ContentPackListEntry& pack : _listPack )
        {
            for ( const ContentPackEntry& entry : pack._manifest.getEntries() )
            {
                if ( entry._kind == kind && entry._owner.empty() == false )
                    outListOwner.push_back( entry._owner );
            }
        }
    }
} // namespace sw

namespace sw
{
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
        return AssetPaths::collectGamePackDomains( engine::getSubsystem<AssetPaths>().getRootFolderPath(), outListPackRoot );
    }

    namespace
    {
        /**
         * @class ContentPackKindSource
         * @brief 콘텐츠 팩들의 매니페스트로 지은 표 하나(GUID → 종류 · 팩 · 소유, 폴더 줄)로 `IAssetKindSource` 를 답합니다.
         * @details 표는 팩을 붙이고 뗄 때(`invalidate`) 더러워지고, 다음 판정이 한 번 다시 짓는다. 붙인 디스크 도메인(테스트 픽스처 · 도구)이 바뀌어도 다시 짓는다.
         *          판정은 에셋 참조를 풀 때마다 불리고 작업 스레드에서도 불리므로 표는 잠금 아래 둔다. 매니페스트 감시는 게임 스레드의 `invalidate` 만 건다.
         */
        class ContentPackKindSource final : public IAssetKindSource
        {
        public:
            ContentPackKindSource()
                : _mutex{}
                , _mapGUID{}
                , _listFolder{}
                , _builtDiskDomainGeneration{ 0 }
                , _listAddedPackRoot{}
                , _listCopy{}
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

            bool tryFindDeclaration( string_view assetID, AssetKindDeclaration& outDeclaration ) const override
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
                for ( const std::pair<string, AssetKindDeclaration>& copy : _listCopy )
                {
                    if ( PathText::isSameAssetID( copy.first, assetID ) )
                    {
                        outDeclaration = copy.second;
                        return true;
                    }
                }
                for ( const std::pair<string, AssetKindDeclaration>& folder : _listFolder )
                {
                    if ( PathText::isPathUnderRoot( folder.first, assetID, RootInclusion::ExcludeRoot ) )
                    {
                        outDeclaration = folder.second;
                        return true;
                    }
                }
                return false;
            }

            expected<string> resolveKind( string_view packRoot, string_view kind, string_view owner ) const override { return ContentPackManifest::resolveKind( packRoot, kind, owner ); }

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
                IContentFolderWatch* const pWatch = engine::findSubsystem<IContentFolderWatch>();
                vector<string>             listContentPack;
                if ( pWatch == nullptr || ContentPackManifest::collectContentPackRoots( listContentPack ) == false )
                    return;
                listPackRoot.insert( listPackRoot.end(), listContentPack.begin(), listContentPack.end() );
                for ( const string& packRoot : listPackRoot )
                {
                    Subscription watch = pWatch->watchAssetFolder( packRoot, { string( ContentPackManifest::kFileSuffix ) }, SW_DELEGATE_METHOD( IContentFolderWatch::ChangedDelegate, &ContentPackKindSource::markDirty, this ) );
                    if ( watch.isActive() )
                        _listWatch.push_back( std::move( watch ) );
                }
            }

            void addPackRoot( string_view packRoot ) override
            {
                ScopedLock<mutex> lock{ _mutex };
                if ( VectorUtil::contains( _listAddedPackRoot, string( packRoot ) ) == false )
                    _listAddedPackRoot.push_back( string( packRoot ) );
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

            void declareCopy( string_view copyID, const AssetKindDeclaration& declaration ) override
            {
                ScopedLock<mutex> lock{ _mutex };
                (void)VectorUtil::removeIf( _listCopy, [copyID]( const std::pair<string, AssetKindDeclaration>& copy )
                { return PathText::isSameAssetID( copy.first, copyID ); } );
                _listCopy.emplace_back( string( copyID ), declaration );
            }

            void removeCopies( string_view copyRoot ) override
            {
                ScopedLock<mutex> lock{ _mutex };
                (void)VectorUtil::removeIf( _listCopy, [copyRoot]( const std::pair<string, AssetKindDeclaration>& copy )
                { return PathText::isPathUnderRoot( copyRoot, copy.first, RootInclusion::ExcludeRoot ); } );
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
                        if ( manifest.error().kind() != ErrorKind::NotFound ) // 매니페스트가 없는 팩은 선언한 데이터가 없다(원본 도메인)
                            SW_LOG_ERROR_ID( "ContentPackKindSource.ManifestInvalid", "%#", manifest.error() );
                        continue;
                    }
                    for ( const ContentPackEntry& entry : manifest->getEntries() )
                    {
                        AssetKindDeclaration declaration{ packRoot, entry._owner, entry._kind };
                        if ( entry._guid.has_value() == false )
                        {
                            _listFolder.emplace_back( PathText::joinPath( PathText::trimTrailingSlashes( packRoot ), entry._folder ), std::move( declaration ) );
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
            mutable unordered_map<AssetGUID, AssetKindDeclaration> _mapGUID               SW_GUARDED_BY( _mutex );
            mutable vector<std::pair<string, AssetKindDeclaration>> _listFolder           SW_GUARDED_BY( _mutex ); ///< 폴더 줄(폴더 id → 선언). 그 아래 파일이 그 종류다
            mutable uint64 _builtDiskDomainGeneration                                     SW_GUARDED_BY( _mutex ); ///< 표를 지을 때의 `AssetPaths::getDiskDomainGeneration`
            vector<string> _listAddedPackRoot                                             SW_GUARDED_BY( _mutex ); ///< 콘텐츠 팩 목록 밖에서 붙인 팩(모드)
            vector<std::pair<string, AssetKindDeclaration>> _listCopy                     SW_GUARDED_BY( _mutex ); ///< 원본 선언을 잇는 사본(사본 id → 선언, `declareCopy`). 표를 다시 지어도 남는다
            mutable unordered_map<string, shared_ptr<const ContentPackList>> _mapPackList SW_GUARDED_BY( _mutex ); ///< 게임 팩(소문자) → 읽어 둔 팩 목록(`findPackList`)
            mutable uint64 _packListEpoch                                                 SW_GUARDED_BY( _mutex ); ///< 목록을 버릴 때마다 오른다 — 읽는 사이 버려진 목록을 담지 않는다
            mutable uint64 _packListDiskDomainGeneration                                  SW_GUARDED_BY( _mutex ); ///< 목록이 기대는 `AssetPaths::getDiskDomainGeneration`
            mutable uint8 _bDirty                                                         SW_GUARDED_BY( _mutex );
            vector<Subscription>                                                          _listWatch; ///< 팩마다 매니페스트 감시(게임 스레드만 만진다)
        };
    } // namespace

    /**
     * @class ContentPackKindSourceSubsystem
     * @brief 매니페스트 종류 칸(`IAssetKindSource`)을 든 엔진 서비스입니다. 공장이 칸에 건다 — 콘텐츠 층의 종류 판정이 이 층을 include 하지 않고 찾는다.
     * @details 칸을 가진 형식은 외부 연결이어야 해서 이름 없는 이름공간 밖에 둔다(칸이 형식의 정적 멤버다, 다른 .cpp 의 칸 서브시스템도 같다). 안에 두면 decltype 에서만 쓰는 숨은 friend `getSubsystemSlotTraits` 를 clang 이 -Wunneeded-internal-declaration 으로 알린다.
     */
    class ContentPackKindSourceSubsystem final : public Subsystem
    {
    public:
        static constexpr const utf8* kSubsystemName = "ContentPackKindSource";

        SubsystemInitResult initializeSubsystem() override
        {
            _kindSource.invalidate(); // 감시 창구가 먼저 섰으면 여기서 매니페스트 감시를 건다(색인을 다시 지을 때도 다시 건다)
            return SubsystemInitResult::Succeeded;
        }
        const utf8* getSubsystemName() const override { return kSubsystemName; }

        IAssetKindSource&            getKindSource() { return _kindSource; }
        const ContentPackKindSource& getPackKindSource() const { return _kindSource; }

    private:
        ContentPackKindSource _kindSource;

        SW_SUBSYSTEM_SLOT( ContentPackKindSourceSubsystem, Required );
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
    SW_ENGINE_SUBSYSTEM_WITH_SLOT( ContentPackKindSourceSubsystem, HostOnly, Process, Shared, (), []( engine::EngineSubsystemFactoryScope& scope, engine::EngineSubsystemBuild& build )
    {
        (void)build;
        ContentPackKindSourceSubsystem& owner = scope.emplaceSubsystem<ContentPackKindSourceSubsystem>();
        (void)scope.exposeMember( owner, owner.getKindSource() ); // 새 범위라 겹치지 않는다
    } );

    // 위 공장이 건 종류 칸이다(`IAssetKindSource.h`).
    SW_ENGINE_SUBSYSTEM_SLOT( IAssetKindSource, GameVisible ); // 게임 쪽 같은 팩 종류 찾기(`GamePackDataUtil::tryMakeSiblingKindPath`)도 묻는다
} // namespace sw
