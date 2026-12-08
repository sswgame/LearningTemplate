#include "pch.h"

#include "Engine/Serialization/Pack/ContentPackManifest.h"

#include "Core/File/PathText.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/Base/EngineSubsystemRegistration.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Content/AssetID.h"
#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetIndex.h"
#include "Engine/Content/AssetPaths.h"
#include "Engine/Content/AssetTypeRegistry.h"
#include "Engine/Content/IAssetKindSource.h"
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

        ContentPackManifest manifest;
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
                manifest._listDependency.push_back( std::move( line._pack ) );
                continue;
            }
            if ( child.isNamed( Internal::kDataName ) == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "the pack manifest has an element other than <Depends> and <Data>", child.getName() } );

            auto [line, bRead] = XMLFields::readPropertiesAndReport<ContentPackDataParams>( child, sourceName );
            if ( bRead == false || line._kind.empty() || line._asset.empty() == line._folder.empty() )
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
        const expected<ContentPackManifest> manifest = load( packRoot );
        if ( manifest.has_value() == false )
            return unexpected( manifest.error() );
        const expected<const ContentPackEntry*> entry = manifest->findKind( packRoot, kind, owner );
        if ( entry.has_value() == false )
            return unexpected( entry.error() );
        const ContentPackEntry& found = **entry;
        return makeEntryID( packRoot, found, found._guid.has_value() ? AssetIndex::resolve( *found._guid ) : nullopt );
    }

    expected<const ContentPackEntry*> ContentPackManifest::findKind( string_view packRoot, string_view kind, string_view owner ) const
    {
        const ContentPackEntry* const pShared = findEntry( kind, {} );
        const ContentPackEntry* const pOwned  = owner.empty() ? nullptr : findEntry( kind, owner );
        if ( pShared != nullptr && pOwned != nullptr )
        {
            Error error{ ErrorKind::InvalidArgument, "the pack manifest lists the kind both for the whole pack and for the owner - keep one (pack, kind, owner)", packRoot };
            error.appendDetail( ", " ).appendDetail( kind ).appendDetail( ", " ).appendDetail( owner );
            return unexpected( error );
        }
        const ContentPackEntry* const pEntry = pOwned != nullptr ? pOwned : pShared;
        if ( pEntry == nullptr )
        {
            Error error{ ErrorKind::NotFound, "the pack manifest does not list the kind (pack, kind, owner)", packRoot };
            error.appendDetail( ", " ).appendDetail( kind ).appendDetail( ", " ).appendDetail( owner );
            return unexpected( error );
        }
        return pEntry;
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
        return std::move( *guidAssetID );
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
        for ( const string& dependency : _listDependency )
        {
            if ( StringUtil::equals( PathText::trimTrailingSlashes( dependency ), root, TextCase::IgnoreCase ) )
                return true;
        }
        return false;
    }

    void ContentPackManifest::collectOwners( string_view kind, vector<string>& outListOwner ) const
    {
        outListOwner.clear();
        for ( const ContentPackEntry& entry : _listEntry )
        {
            if ( entry._kind == kind && entry._owner.empty() == false )
                outListOwner.push_back( entry._owner );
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
         * @brief 콘텐츠 팩들의 매니페스트로 `IAssetKindSource` 를 답합니다. 묻을 때마다 매니페스트를 읽는다 — 에디터가 고친 매니페스트 · 붙인 디스크 도메인(테스트 · 도구)이 바로 보인다.
         * @details 판정은 에디터의 카탈로그 검사 · 타입 있는 참조 대입처럼 드물게 부른다. 팩 몇 개의 작은 글이라 캐시를 두지 않는다(shortcut: 판정이 프레임마다 불리면 색인 세대로 캐시한다).
         */
        class ContentPackKindSource final : public IAssetKindSource
        {
        public:
            bool tryFindDeclaration( string_view assetID, AssetKindDeclaration& outDeclaration ) const override
            {
                vector<string> listPackRoot;
                if ( ContentPackManifest::collectContentPackRoots( listPackRoot ) == false )
                {
                    SW_LOG_ERROR_ID( "ContentPackKindSource.PacksUnlisted", "The content packs could not be listed - '%#' has no declared kind", assetID );
                    return false;
                }
                vector<string> listDiskDomain;
                engine::getSubsystem<AssetPaths>().collectMountedDiskDomains( listDiskDomain ); // 붙인 디스크 도메인(테스트 픽스처 · 도구)도 팩이다
                listPackRoot.insert( listPackRoot.end(), listDiskDomain.begin(), listDiskDomain.end() );
                for ( const string& packRoot : listPackRoot )
                {
                    const expected<ContentPackManifest> manifest = ContentPackManifest::load( packRoot );
                    if ( manifest.has_value() == false )
                    {
                        if ( manifest.error().kind() != ErrorKind::NotFound ) // 매니페스트가 없는 팩은 선언한 데이터가 없다(엔진 · 원본 도메인)
                            SW_LOG_ERROR_ID( "ContentPackKindSource.ManifestInvalid", "%# '%#'", manifest.error().message(), manifest.error().detail() );
                        continue;
                    }
                    for ( const ContentPackEntry& entry : manifest->getEntries() )
                    {
                        if ( isDeclaring( packRoot, entry, assetID ) == false )
                            continue;
                        outDeclaration = AssetKindDeclaration{ packRoot, entry._owner, entry._kind };
                        return true;
                    }
                }
                return false;
            }

            expected<string> resolveKind( string_view packRoot, string_view kind, string_view owner ) const override { return ContentPackManifest::resolveKind( packRoot, kind, owner ); }

        private:
            /** @brief 줄 @p entry 가 에셋 @p assetID 를 적었으면(GUID 가 그 자리이거나, 적은 폴더 아래 파일이면) true 입니다. */
            static bool isDeclaring( string_view packRoot, const ContentPackEntry& entry, string_view assetID )
            {
                if ( entry._guid.has_value() == false )
                    return PathText::isPathUnderRoot( PathText::joinPath( PathText::trimTrailingSlashes( packRoot ), entry._folder ), assetID, RootInclusion::ExcludeRoot );
                const optional<string> declaredID = AssetIndex::resolve( *entry._guid );
                return declaredID.has_value() && StringUtil::equals( *declaredID, assetID, TextCase::IgnoreCase );
            }
        };

        /**
         * @class ContentPackKindSourceSubsystem
         * @brief 매니페스트 종류 칸(`IAssetKindSource`)을 든 엔진 서비스입니다. 공장이 칸에 건다 — 콘텐츠 층의 종류 판정이 이 층을 include 하지 않고 찾는다.
         */
        class ContentPackKindSourceSubsystem final : public Subsystem
        {
        public:
            static constexpr const utf8* kSubsystemName = "ContentPackKindSource";

            SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
            void                shutdownSubsystem() override {}
            const utf8*         getSubsystemName() const override { return kSubsystemName; }

            IAssetKindSource& getKindSource() { return _kindSource; }

        private:
            ContentPackKindSource _kindSource;

            SW_SUBSYSTEM_SLOT( ContentPackKindSourceSubsystem, Required );
        };
    } // namespace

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
