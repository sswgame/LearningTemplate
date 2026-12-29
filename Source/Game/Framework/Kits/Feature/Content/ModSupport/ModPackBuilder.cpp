#include "pch.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModPackBuilder.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/AssetPackIndex.h"
#include "Engine/Data/Content/AssetIndex.h"
#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/Pack/PackStreamWriter.h"
#include "Engine/Data/Serialization/Reference/AssetDatabase.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialTagIndex.h"
#include "Engine/System/Config/Pack/PackConfig.h"
#include "Engine/System/Config/Pack/PackStorageSettings.h"

#include "Game/Framework/Kits/Feature/Content/ModSupport/ModManifest.h"
#include "Game/Framework/Kits/Feature/Content/ModSupport/ModSupportSettings.h"

namespace sw
{
    namespace
    {
        /** @brief 팩 항목 하나입니다. 원본 파일(`_sourcePath`)이거나, 원본 경로가 비면 바이트를 든 만든 색인이다. 스트림 쓰기 차례인 경로 해시는 한 번만 잰다. */
        struct ModPackEntry
        {
            uint64        _pathHash{ 0 };
            string        _entryPath{}; ///< 팩 안 경로(정규형 에셋 id)
            AbsolutePath  _sourcePath{};
            vector<uint8> _listGeneratedByte{};
        };

        struct ModPackBuilderInternal
        {
            /** @brief 원본 파일 바이트를 읽습니다. 못 읽으면 이유를 남기고 false 입니다. */
            [[nodiscard]] static bool readSource( const ModPackEntry& entry, vector<uint8>& outBytes )
            {
                if ( FileUtil::readFile( entry._sourcePath, outBytes ).has_value() )
                    return true;
                SW_LOG_ERROR_ID( "ModPackBuilder.CannotRead", "Mod source file '%#' could not be read", entry._sourcePath.str() );
                return false;
            }

            /** @brief 만든 색인 @p index 를 팩 루트 항목(`TIndex::kFileName`)으로 더합니다. 빈 색인은 싣지 않는다. 글을 못 만들면 이유를 남기고 false 입니다. */
            template <typename TIndex>
            [[nodiscard]] static bool addGeneratedIndex( const TIndex& index, const AbsolutePath& contentFolder, vector<ModPackEntry>& inoutListEntry )
            {
                if ( index._listEntry.empty() )
                    return true;
                const expected<string> indexText = index.makeText();
                if ( indexText.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "ModPackBuilder.IndexInvalid", "Mod '%#' index '%#' - %#", contentFolder.str(), TIndex::kFileName, indexText.error() );
                    return false;
                }
                ModPackEntry entry;
                entry._entryPath = string{ TIndex::kFileName };
                entry._pathHash  = PackStreamWriter::makePathHash( entry._entryPath );
                entry._listGeneratedByte.assign( indexText->begin(), indexText->end() );
                inoutListEntry.push_back( std::move( entry ) );
                return true;
            }

            /** @brief 스트림 쓰기가 받는 차례(경로 해시 순)로 세웁니다. */
            static void sortByPathHash( vector<ModPackEntry>& inoutListEntry )
            {
                VectorUtil::sort( inoutListEntry, []( const ModPackEntry& left, const ModPackEntry& right )
                { return left._pathHash < right._pathHash; } );
            }
        };
    } // namespace

    void ModPackBuilder::addIdentity( const string& relativePath, const vector<uint8>& bytes, AssetPackIndex& inoutIndex )
    {
        // 정체성 색인은 모드가 새로 더한 에셋(`mods/` 아래)만 싣는다. 덮어쓰는 기본 에셋은 기본 GUID 를 그대로 지니고, 그 줄은 마운트 검사(`ModSession.IndexOutsideMod`)가 모드 전체를 거절한다.
        if ( AssetPaths::isUnderDomain( relativePath, ModManifest::kModDomainRoot ) == false )
            return;
        const string_view text( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
        if ( AssetMeta::isSidecarPath( relativePath ) == false )
            return; // 정체성은 곁의 `.meta` 만 든다
        AssetMeta                 meta;
        const optional<AssetGUID> guid = meta.parseXML( text, relativePath );
        if ( guid.has_value() )
            inoutIndex._listEntry.push_back( AssetPackIndex::Entry{ *guid, string( AssetMeta::getSourcePath( relativePath ) ) } );
    }

    bool ModPackBuilder::addMaterialTags( const string& relativePath, const vector<uint8>& bytes, const AbsolutePath& sourcePath, MaterialTagIndex& inoutIndex )
    {
        if ( StringUtil::endsWith( relativePath, Material::kExtension ) == false )
            return true;
        const string_view          text( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() );
        const shared_ptr<Material> material = Material::create();
        if ( material->loadFromDetachedText( text ) == false )
        {
            SW_LOG_ERROR_ID( "ModPackBuilder.MaterialUnreadable", "Mod material '%#' could not be read for the material index", relativePath );
            return false;
        }
        // 열쇠는 팩 색인과 같은 참조 글이다 — 곁 `.meta` 의 GUID 가 있으면 GUID 참조(덮어쓴 기본 머티리얼은 기본 줄을 이긴다), 없으면 전체 에셋 id.
        const AbsolutePath  metaPath = AssetMeta::makePath( sourcePath );
        string              metaText;
        optional<AssetGUID> guid;
        if ( FileUtil::isRegularFile( metaPath ) && FileUtil::readTextFile( metaPath, metaText ).has_value() )
            guid = AssetMeta::findGUID( metaText );
        inoutIndex._listEntry.push_back( MaterialTagIndex::makeEntry( AssetIndex::makeReferenceText( relativePath, guid ), *material ) );
        return true;
    }

    bool ModPackBuilder::buildFromFolder( const AbsolutePath& contentFolder, const AbsolutePath& packPath, const ModSupportSettings& settings, const PackStorageSettings& storage )
    {
        vector<AbsolutePath> listFilePath;
        if ( FileUtil::collectFiles( contentFolder, {}, listFilePath, ScanDepth::Recursive ) == false )
        {
            SW_LOG_ERROR_ID( "ModPackBuilder.CannotList", "Mod source folder '%#' could not be listed", contentFolder.str() );
            return false;
        }
        using Internal = ModPackBuilderInternal;
        AssetPackIndex   identityIndex; // 모드 에셋의 GUID 색인 — 런타임이 도메인 색인 뒤 층으로 합친다(`AssetManager`, 줄은 전체 에셋 id)
        MaterialTagIndex materialIndex; // 모드 머티리얼의 태그 색인 — 같은 층 규칙(`MaterialTagIndex::loadMounted`)
        // 스트림 쓰기는 경로 해시 순만 받는다 — 경로를 먼저 다 보고(정규형 · 크기) 해시로 세운 뒤 하나씩 읽어 담는다(팩 전체를 들지 않는다).
        vector<ModPackEntry> listEntry;
        listEntry.reserve( listFilePath.size() );
        uint64 unpackedBytes = 0;
        for ( const AbsolutePath& filePath : listFilePath )
        {
            // 묶은 팩은 남에게 건네지므로 링크를 푼 자리로 가둔다. 폴더 안의 파일 링크가 밖(사용자 폴더의 비밀)을 가리키면 글 판정만으로는 팩에 든다.
            string relativePath;
            if ( FileUtil::isPathUnderFolder( contentFolder, filePath ) == false || FileUtil::tryMakeRelativePath( contentFolder, filePath, relativePath ) == false )
            {
                SW_LOG_ERROR_ID( "ModPackBuilder.OutsideFolder", "Mod source file '%#' is not under '%#'", filePath.str(), contentFolder.str() );
                return false;
            }
            relativePath = PathUtil::normalizeSeparators( relativePath );
            if ( AssetPaths::normalizeAssetID( relativePath ) != relativePath )
            {
                SW_LOG_ERROR_ID( "ModPackBuilder.BadPath", "Mod source file '%#' is not an asset id in normal form (lowercase, '/', no '..')", relativePath );
                return false;
            }
            // 덮어쓰는 기본 에셋의 `.meta`(에셋과 함께 베껴 온 것)는 담지 않는다 — 정체성은 기본 색인의 것이고, 담으면 밝히지 않은 항목이 된다
            if ( AssetMeta::isSidecarPath( relativePath ) && AssetPaths::isUnderDomain( relativePath, ModManifest::kModDomainRoot ) == false )
                continue;
            FileStat entryStat{};
            if ( FileUtil::tryGetFileStat( filePath, entryStat ) == false || entryStat._sizeBytes > settings._maxEntryBytes )
            {
                SW_LOG_ERROR_ID( "ModPackBuilder.FileTooLarge", "Mod source file '%#' is unreadable or larger than %# bytes", relativePath, settings._maxEntryBytes );
                return false;
            }
            unpackedBytes += entryStat._sizeBytes; // 마운트 전 검사(`ModSession::validatePack`)와 같은 합 상한 — 묶은 팩이 그 검사에서 지지 않게 한다
            if ( unpackedBytes > settings._maxUnpackedBytes )
            {
                SW_LOG_ERROR_ID( "ModPackBuilder.FolderTooLarge", "Mod source folder '%#' holds more than %# bytes", contentFolder.str(), settings._maxUnpackedBytes );
                return false;
            }
            ModPackEntry entry;
            entry._pathHash   = PackStreamWriter::makePathHash( relativePath );
            entry._entryPath  = std::move( relativePath );
            entry._sourcePath = filePath;
            listEntry.push_back( std::move( entry ) );
        }
        if ( listEntry.size() > settings._maxEntryCount )
        {
            SW_LOG_ERROR_ID( "ModPackBuilder.TooManyFiles", "Mod source folder '%#' has %# files, more than the %# a mod pack may hold", contentFolder.str(), listEntry.size(),
                             settings._maxEntryCount );
            return false;
        }
        Internal::sortByPathHash( listEntry );

        // 정체성 색인(모드 에셋의 GUID — 런타임이 도메인 색인 뒤 층으로 합친다, `AssetManager`)은 모든 파일을 본 뒤에야 정해진다. 스트림 쓰기는 경로 해시 순만 받으므로
        // 색인을 먼저 만들어 그 경로 해시 자리에 끼운다(파일을 한 번 더 읽는다 — 모드 팩은 항목 수 · 크기 상한 안이다).
        for ( const ModPackEntry& entry : listEntry )
        {
            vector<uint8> bytes;
            if ( Internal::readSource( entry, bytes ) == false )
                return false;
            addIdentity( entry._entryPath, bytes, identityIndex );
            if ( addMaterialTags( entry._entryPath, bytes, entry._sourcePath, materialIndex ) == false )
                return false;
        }
        // 만든 색인(팩 루트의 글 파일)은 원본 경로가 빈 항목으로 같은 차례에 끼운다.
        if ( Internal::addGeneratedIndex( identityIndex, contentFolder, listEntry ) == false || Internal::addGeneratedIndex( materialIndex, contentFolder, listEntry ) == false )
            return false;
        Internal::sortByPathHash( listEntry );

        PackWriterDesc desc; // 도메인 없음 — 항목이 전체 에셋 경로인 패치 팩이다(`mods/<id>/…` 와 덮어쓰는 기본 에셋이 한 팩에 든다)
        desc._blockSize        = settings._packBlockSize;
        desc._writeWindowBytes = settings._maxEntryBytes; // 창은 항목 하나의 한계와 같다 — 모드 팩의 메모리 상한이 이미 받아들인 값이다
        PackStreamWriter writer;
        expected<void>   step = writer.open( packPath, desc );
        for ( size_t index = 0; index < listEntry.size() && step.has_value(); ++index )
        {
            ModPackEntry& entry = listEntry[index];
            vector<uint8> bytes;
            if ( entry._sourcePath.empty() )
                bytes = std::move( entry._listGeneratedByte );
            else if ( Internal::readSource( entry, bytes ) == false )
                return false;
            const expected<PackEntryStorage> entryStorage = PackEntryStorageRule::select( entry._entryPath, storage._listStoredExtension ); // 쿠커와 같은 규칙
            if ( entryStorage.has_value() == false )
                return false; // 규칙이 이유를 남겼다
            step = writer.append( entry._entryPath, *entryStorage, std::move( bytes ) );
        }
        const expected<PackStreamWriter::WriteResult> closed = step.has_value() ? writer.close() : expected<PackStreamWriter::WriteResult>( unexpected( step.error() ) );
        if ( closed.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ModPackBuilder.CannotWrite", "Mod pack '%#' could not be written: %#", packPath.str(), closed.error() );
            return false;
        }
        return true;
    }
} // namespace sw
