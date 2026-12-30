#include "pch.h"

#include "Editor/Base/Asset/AssetSourceLocator.h"

#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"

#include "Editor/Base/Asset/AssetImportPipeline.h"
#include "Editor/Base/Asset/EditorContentScan.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"
#include "Engine/System/Config/ConfigReader.h"

namespace sw::editor
{
    namespace
    {
        struct AssetSourceLocatorInternal
        {
            /** @brief 원본 @p sourcePath 곁 서술이 적은 저장소 주소입니다. 서술이 없거나 읽지 못했거나 곁의 파일을 적었으면 없음입니다. */
            static optional<AssetSourceAddress> findStoredAddress( const DiskPath& sourcePath )
            {
                const DiskPath metaPath = AssetMeta::makePath( sourcePath );
                string         text;
                AssetMeta      meta;
                if ( FileUtil::readOptionalTextFile( metaPath, text ) != ReadResult::Read || meta.parseXML( text, metaPath.str() ).has_value() == false )
                    return nullopt;
                optional<AssetSourceAddress> address = AssetSourceAddress::tryParse( meta._source );
                if ( address.has_value() == false || address->isStoredExternally() == false )
                    address = nullopt;
                return address;
            }

            /** @brief 원본의 바이트가 있는 파일입니다. 저장소 주소를 풀지 못한 까닭은 오류로 남기고, 없는 파일은 부르는 쪽이 알린다. */
            static optional<DiskPath> resolveOrReport( const DiskPath& sourcePath )
            {
                const expected<DiskPath> contentPath = AssetSourceLocator::resolve( sourcePath );
                if ( contentPath.has_value() )
                    return *contentPath;
                if ( findStoredAddress( sourcePath ).has_value() )
                    SW_LOG_ERROR_ID( "AssetSourceLocator.StoredSourceNotFound", "Source '%#': %#", sourcePath.str(), contentPath.error() );
                return nullopt;
            }

            /** @brief 저장소 안의 파일 자리입니다(`<뿌리>/<앞 두 자>/<다음 두 자>/<SHA-256>`). */
            static AbsolutePath makeStorePath( const AbsolutePath& storeRoot, const AssetSourceAddress& address )
            {
                const string_view hash = address._contentHash;
                return storeRoot.join( hash.substr( 0, 2 ) ).join( hash.substr( 2, 2 ) ).join( hash );
            }
        };
    } // namespace

    expected<DiskPath> AssetSourceLocator::resolve( const DiskPath& sourcePath )
    {
        if ( FileUtil::isRegularFile( sourcePath ) )
            return sourcePath;
        const expected<AbsolutePath> storeRoot = loadStoreRoot();
        if ( storeRoot.has_value() == false )
            return unexpected( storeRoot.error() );
        return resolveInStore( sourcePath, *storeRoot );
    }

    expected<DiskPath> AssetSourceLocator::resolveInStore( const DiskPath& sourcePath, const AbsolutePath& storeRoot )
    {
        if ( FileUtil::isRegularFile( sourcePath ) )
            return sourcePath;
        const optional<AssetSourceAddress> address = AssetSourceLocatorInternal::findStoredAddress( sourcePath );
        if ( address.has_value() == false )
            return unexpected( Error{ Error::Type::NotFound, "the source file is missing and its .meta names no stored source", sourcePath.str() } );
        AbsolutePath storePath = AssetSourceLocatorInternal::makeStorePath( storeRoot, *address );
        if ( FileUtil::isRegularFile( storePath ) )
            return storePath;
        return unexpected( Error{ Error::Type::NotFound, "the source is not in the local source store - fetch it first", storePath.str() } );
    }

    bool AssetSourceLocator::readBytes( const DiskPath& sourcePath, vector<uint8>& outBytes )
    {
        const optional<DiskPath> contentPath = AssetSourceLocatorInternal::resolveOrReport( sourcePath );
        return contentPath.has_value() && FileUtil::readFile( *contentPath, outBytes ).has_value() && outBytes.empty() == false;
    }

    uint64 AssetSourceLocator::computeHash( const DiskPath& sourcePath )
    {
        const optional<DiskPath> contentPath = AssetSourceLocatorInternal::resolveOrReport( sourcePath );
        if ( contentPath.has_value() == false )
            return 0;
        const expected<uint64> hash = AssetImportPipeline::computeFileHash( *contentPath );
        if ( hash.has_value() )
            return *hash;
        SW_LOG_ERROR_ID( "AssetSourceLocator.SourceUnreadable", "원본 '%#' 의 해시를 구하지 못했습니다: %#", sourcePath.str(), hash.error() );
        return 0;
    }

    void AssetSourceLocator::collectStoredSources( const AbsolutePath& folder, vector<AbsolutePath>& inoutListSourcePath )
    {
        unordered_set<string> uniqueListed;
        for ( const AbsolutePath& path : inoutListSourcePath )
        {
            uniqueListed.insert( path.str() );
        }
        vector<AbsolutePath> listMetaPath;
        (void)EditorContentScan::collectSidecarFiles( folder, listMetaPath, ScanDepth::Recursive ); // 폴더를 훑지 못한 까닭은 FileUtil 이 남긴다
        for ( const AbsolutePath& metaPath : listMetaPath )
        {
            const AbsolutePath sourcePath = metaPath.removeExtension(); // `.meta` 를 뗀 원본
            if ( ContainerUtil::contains( uniqueListed, sourcePath.str() ) || FileUtil::isRegularFile( sourcePath ) )
                continue; // 파일이 있다(거의 모든 원본 — 서술을 열지 않는다)
            if ( AssetSourceLocatorInternal::findStoredAddress( sourcePath ).has_value() )
                inoutListSourcePath.push_back( sourcePath );
        }
    }

    expected<AbsolutePath> AssetSourceLocator::loadStoreRoot()
    {
        const expected<AssetSourceStoreConfig> config = ConfigReader::readConfig( AssetSourceStoreConfig::kConfigFile );
        if ( config.has_value() == false )
            return unexpected( config.error() );
        if ( config->_root.empty() == false )
            return ProcessRoots::get()._state.join( config->_root ); // 받은 원본은 지우면 다시 받아야 하는 상태다(파생물이 아니다)
        string environmentRoot;
        if ( Process::tryReadEnvironmentNonEmpty( config->_rootEnvironment, environmentRoot ) == false )
            return unexpected( Error{ Error::Type::NotFound, "the source store environment variable is not set", config->_rootEnvironment } );
        const optional<AbsolutePath> environmentPath = AbsolutePath::tryMake( environmentRoot );
        if ( environmentPath.has_value() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the source store environment variable is not an absolute path", environmentRoot } );
        return *environmentPath;
    }
} // namespace sw::editor
