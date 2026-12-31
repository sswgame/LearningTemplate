#include "pch.h"

#include "Editor/Base/Asset/AssetSourceLocator.h"

#include "Core/Container/unordered_set.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/Process/Process.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Editor/Base/Asset/AssetImportPipeline.h"
#include "Editor/Base/Asset/EditorContentScan.h"
#include "Editor/Base/Asset/EditorImporterRegistration.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Data/Serialization/JSON/JSONDocument.h"
#include "Engine/Data/Serialization/Reference/AssetMeta.h"
#include "Engine/System/Config/ConfigReader.h"

#include "Foundation/Compression/CompressionStream.h"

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

            /** @brief 파일 @p contentPath 가 압축해 둔 원본이면 true 입니다. 앞머리만 읽는다. 못 읽으면 false 이고 이어서 전체를 읽는 쪽이 알린다. */
            static bool isCompressedFile( const DiskPath& contentPath )
            {
                FileStat fileStat{};
                if ( FileUtil::tryGetFileStat( contentPath, fileStat ) == false || fileStat._sizeBytes < sizeof( CompressionHeader ) )
                    return false;
                vector<uint8> head;
                return FileUtil::readFile( contentPath, head, ByteRange{ 0, sizeof( CompressionHeader ) } ).has_value() && CompressionStream::isStream( head );
            }

            /** @brief 문제 한 줄(`<경로>: <까닭>`)을 @p inoutSummary 에 더합니다. */
            static void addProblem( const AbsolutePath& path, string_view reason, AssetImportSummary& inoutSummary )
            {
                StringBuilder<constant::buffer::kMax512> problem;
                problem.appendFormat( "%#: %#", path.str(), reason );
                inoutSummary._listProblem.push_back( problem.toString() );
            }

            /** @brief 원본 파일 하나를 압축해 제자리에 씁니다(`compressSources` 의 한 걸음). @return 줄인 바이트 수입니다. 그대로 두었으면 0 이다. */
            static uint64 compressFile( const AbsolutePath& path, int32 level, WriteMode mode, AssetImportSummary& inoutSummary )
            {
                ++inoutSummary._sourceCount;
                vector<uint8> bytes;
                if ( FileUtil::readFile( path, bytes ).has_value() == false )
                {
                    addProblem( path, "원본을 읽지 못했습니다", inoutSummary );
                    return 0;
                }
                if ( bytes.empty() || CompressionStream::isStream( bytes ) )
                    return 0;
                vector<uint8> compressed;
                if ( CompressionStream::compressBuffer( bytes.data(), bytes.size(), compressed, CompressionCodecType::Zstd, level ) == false )
                {
                    addProblem( path, "원본을 압축하지 못했습니다", inoutSummary );
                    return 0;
                }
                if ( compressed.size() >= bytes.size() )
                    return 0; // 이미 압축된 내용이거나, 받지 않은 Git LFS 파일의 포인터 글(130 바이트쯤)이다
                const uint64 savedBytes = bytes.size() - compressed.size();
                if ( mode == WriteMode::CheckOnly )
                {
                    addProblem( path, "압축하지 않은 원본입니다 - App --compress-sources 로 압축합니다", inoutSummary );
                    return savedBytes;
                }
                // 원본은 다시 만들 수 없다 — 덮기 전에 되풀어 같은 바이트인지 본다.
                vector<uint8> restored;
                if ( CompressionStream::decompressBuffer( compressed.data(), compressed.size(), restored ) == false || restored != bytes )
                {
                    addProblem( path, "압축한 원본이 원래 바이트로 풀리지 않아 그대로 두었습니다", inoutSummary );
                    return 0;
                }
                if ( FileUtil::writeFile( path, compressed ).has_value() == false )
                {
                    addProblem( path, "압축한 원본을 쓰지 못했습니다", inoutSummary );
                    return 0;
                }
                ++inoutSummary._importedCount;
                return savedBytes;
            }

            /** @brief 등록 줄의 전체 실행입니다(`EditorImporterRegistration::_pfnImportAll`). */
            static bool compressAll( const AssetPaths& assetPaths, WriteMode mode, AssetImportSummary& inoutSummary )
            {
                return AssetSourceLocator::compressSources( assetPaths.getRootFolderPath(), mode, inoutSummary );
            }
        };
    } // namespace

    void AssetSourceStoreConfig::validate( ValidationContext& context ) const
    {
        if ( _root.empty() == _rootEnvironment.empty() )
            context.addError( "AssetSourceStoreConfig.Invalid", "the source store needs exactly one of _root or _rootEnvironment" );
        for ( const string& extension : _listCompressedExtension )
        {
            // 빈 글은 확장자 거르기에서 "모두" 다(`FileExtensionFilter`) — 원본 전부를 압축하게 된다.
            if ( extension.size() < 2 || extension[0] != '.' )
                context.addError( "AssetSourceStoreConfig.InvalidExtension", "_listCompressedExtension '%#' is not an extension with its dot", extension );
        }
        if ( CompressionCodecTypeInfo::isLevelSupported( CompressionCodecType::Zstd, _compressionLevel ) == false )
            context.addError( "AssetSourceStoreConfig.LevelOutOfCodecRange", "_compressionLevel %# is outside what Zstd accepts", _compressionLevel );
    }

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
        const bool               bRead       = contentPath.has_value() && FileUtil::readFile( *contentPath, outBytes ).has_value();
        if ( bRead == false || outBytes.empty() )
            return false;
        if ( CompressionStream::isStream( outBytes ) == false )
            return true;
        vector<uint8> compressed;
        compressed.swap( outBytes );
        if ( CompressionStream::decompressBuffer( compressed.data(), compressed.size(), outBytes ) )
            return true;
        SW_LOG_ERROR_ID( "AssetSourceLocator.CompressedSourceBroken", "압축해 둔 원본 '%#' 를 풀지 못했습니다", sourcePath.str() );
        return false;
    }

    uint64 AssetSourceLocator::computeHash( const DiskPath& sourcePath )
    {
        const optional<DiskPath> contentPath = AssetSourceLocatorInternal::resolveOrReport( sourcePath );
        if ( contentPath.has_value() == false )
            return 0;
        if ( AssetSourceLocatorInternal::isCompressedFile( *contentPath ) )
        {
            // shortcut: 압축한 원본은 도장 캐시(`ContentHash::computeFile`)를 쓰지 않고 대조마다 푼다, 원본 대조가 느려지면 푼 해시를 도장과 함께 캐시한다.
            vector<uint8> bytes;
            return readBytes( *contentPath, bytes ) ? ContentHash::computeBytesHash( bytes ) : 0;
        }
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

    bool AssetSourceLocator::compressSources( const AbsolutePath& contentRoot, WriteMode mode, AssetImportSummary& inoutSummary )
    {
        const expected<AssetSourceStoreConfig> config = ConfigReader::readConfig( AssetSourceStoreConfig::kConfigFile );
        if ( config.has_value() == false )
        {
            SW_LOG_ERROR_ID( "AssetSourceLocator.CannotCompressWithoutConfig", "원본 압축 설정을 읽지 못했습니다: %#", config.error() );
            return false;
        }
        uint64 savedBytes = 0;
        for ( const string& extension : config->_listCompressedExtension )
        {
            vector<AbsolutePath> listPath;
            if ( EditorContentScan::collectFiles( contentRoot, extension, listPath, ScanDepth::Recursive ) == false )
            {
                AssetSourceLocatorInternal::addProblem( contentRoot, "콘텐츠 폴더를 끝까지 훑지 못했습니다", inoutSummary );
                return true;
            }
            for ( const AbsolutePath& path : listPath )
            {
                if ( AssetPaths::findRootType( AssetPaths::toContentAssetID( contentRoot, path.str() ) ) == ContentRootType::Source )
                    savedBytes += AssetSourceLocatorInternal::compressFile( path, config->_compressionLevel, mode, inoutSummary );
            }
        }
        SW_LOG_INFO_ID( "AssetSourceLocator.SourcesCompressed", "원본 압축: %# 개 가운데 %# 개를 썼고 %# 바이트를 줄입니다", inoutSummary._sourceCount, inoutSummary._importedCount, savedBytes );
        return true;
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

    SW_EDITOR_REGISTER( EditorImporterRegistration, SourceCompression, { "SourceCompression", 0 }, &AssetSourceLocatorInternal::compressAll );
} // namespace sw::editor
