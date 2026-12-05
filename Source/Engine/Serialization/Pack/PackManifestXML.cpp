#include "pch.h"

#include "Engine/Serialization/Pack/PackManifestXML.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/PathText.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Foundation/File/IContentFileSource.h"

#include <charconv>

namespace sw
{
    namespace
    {
        struct PackManifestXMLInternal
        {
            static constexpr const utf8* kChunkRoot     = "PackChunks";
            static constexpr const utf8* kChunkName     = "Chunk";
            static constexpr const utf8* kPackName      = "Pack";
            static constexpr const utf8* kSceneName     = "Scene";
            static constexpr const utf8* kNameAttribute = "name";
            static constexpr const utf8* kIDAttribute   = "id";
            static constexpr const utf8* kSizeAttribute = "size";
            static constexpr const utf8* kHashAttribute = "hash";
            static constexpr size_t      kSizeTextBytes = 24; ///< uint64 십진 글(20 자리)이 들어가는 칸
            static constexpr const utf8* kPatchRoot     = "PackPatch";
            static constexpr const utf8* kRemovedName   = "Removed";
            static constexpr const utf8* kRecordRoot    = "PackBuild";
            static constexpr const utf8* kEntryName     = "Entry";
            static constexpr const utf8* kPatchingChain = "chain";
            static constexpr const utf8* kPatchingNone  = "none";

            /** @brief 팩은 목록과 같은 폴더의 파일이다. 폴더를 벗어나는 이름을 받지 않는다. */
            static bool isPlainFileName( string_view name ) { return name.empty() == false && name.find_first_of( "/\\" ) == string_view::npos && name != ".."; }

            /** @brief 십진 글 전체가 uint64 하나면 true 입니다(앞뒤 공백 · 부호 · 남는 글자는 거절). */
            static bool tryParseDecimal( string_view text, uint64& outValue )
            {
                const auto [pEnd, error] = std::from_chars( text.data(), text.data() + text.size(), outValue );
                return text.empty() == false && error == std::errc{} && pEnd == text.data() + text.size();
            }
        };
    } // namespace

    bool PackManifestXML::parse( string_view xmlText, string_view sourceName, PackChunkManifest& outManifest )
    {
        using Internal = PackManifestXMLInternal;
        outManifest    = PackChunkManifest{};
        XMLDocument document;
        if ( document.parse( xmlText, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.NotXML", "Pack chunk manifest %# is not valid XML: %#", sourceName, document.getLastError() );
            return false;
        }
        const XMLNode root = document.getRoot( Internal::kChunkRoot );
        if ( root.isValid() == false )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.NoRoot", "Pack chunk manifest %# has no <%#> root", sourceName, Internal::kChunkRoot );
            return false;
        }
        for ( XMLNode chunk = root.findChild( Internal::kChunkName ); chunk.isValid(); chunk = chunk.findNextSibling( Internal::kChunkName ) )
        {
            PackChunkFiles files;
            files._name = string( chunk.getAttributeText( Internal::kNameAttribute ) );
            for ( XMLNode pack = chunk.findChild( Internal::kPackName ); pack.isValid(); pack = pack.findNextSibling( Internal::kPackName ) )
            {
                const string_view packName = pack.getText();
                if ( Internal::isPlainFileName( packName ) == false )
                {
                    SW_LOG_ERROR_ID( "PackChunkManifest.PackName", "Pack chunk manifest %#: chunk '%#' names pack '%#' - it must be a plain file name in the pack folder", sourceName, files._name, packName );
                    return false;
                }
                // 크기 · 내용 해시는 받은 청크를 견줄 값이라 필수다. 없는 목록을 "견주지 않음" 으로 받지 않는다.
                PackChunkPackFile packFile;
                packFile._fileName = string( packName );
                if ( Internal::tryParseDecimal( pack.getAttributeText( Internal::kSizeAttribute ), packFile._sizeBytes ) == false ||
                     Hash::tryParseText( pack.getAttributeText( Internal::kHashAttribute ), packFile._contentHash ) == false )
                {
                    SW_LOG_ERROR_ID( "PackChunkManifest.PackSizeHash", "Pack chunk manifest %#: pack '%#' needs a decimal size and a %#-digit hex hash - cook it again", sourceName, packName,
                                     Hash::kTextDigitCount );
                    return false;
                }
                files._listPack.push_back( std::move( packFile ) );
            }
            if ( files._name.empty() || files._listPack.empty() )
            {
                SW_LOG_ERROR_ID( "PackChunkManifest.EmptyChunk", "Pack chunk manifest %#: a chunk needs a name and at least one pack ('%#')", sourceName, files._name );
                return false;
            }
            if ( outManifest.addChunk( std::move( files ), sourceName ) == false )
                return false;
        }
        for ( XMLNode scene = root.findChild( Internal::kSceneName ); scene.isValid(); scene = scene.findNextSibling( Internal::kSceneName ) )
        {
            PackSceneEntry entry;
            entry._sceneID = string( scene.getAttributeText( Internal::kIDAttribute ) );
            for ( XMLNode chunk = scene.findChild( Internal::kChunkName ); chunk.isValid(); chunk = chunk.findNextSibling( Internal::kChunkName ) )
            {
                entry._listChunk.emplace_back( chunk.getText() ); // 다른 도메인의 청크일 수 있다. 합친 뒤 씬을 열 때 본다(`appendScenePackFiles`)
            }
            if ( outManifest.addScene( std::move( entry ), sourceName ) == false )
                return false;
        }
        return true;
    }

    string PackManifestXML::makeText( const PackChunkManifest& manifest )
    {
        using Internal = PackManifestXMLInternal;
        XMLDocument   document;
        const XMLNode root = document.appendRoot( Internal::kChunkRoot );
        for ( const PackChunkFiles& files : manifest.getChunks() )
        {
            const XMLNode chunk = root.appendChild( Internal::kChunkName );
            chunk.appendAttribute( Internal::kNameAttribute, string_view( files._name ) );
            for ( const PackChunkPackFile& pack : files._listPack )
            {
                const XMLNode packNode = chunk.appendChild( Internal::kPackName, pack._fileName );
                utf8          arrSize[Internal::kSizeTextBytes]; // XML 숫자 속성은 32 비트까지라 글로 쓴다
                const auto [pSizeEnd, sizeError] = std::to_chars( arrSize, arrSize + sizeof( arrSize ), pack._sizeBytes );
                (void)sizeError;
                packNode.appendAttribute( Internal::kSizeAttribute, string_view{ arrSize, static_cast<size_t>( pSizeEnd - arrSize ) } );
                packNode.appendAttribute( Internal::kHashAttribute, string_view( HexUtil::encodeUint64( pack._contentHash ) ) );
            }
        }
        for ( const PackSceneEntry& entry : manifest.getScenes() )
        {
            const XMLNode scene = root.appendChild( Internal::kSceneName );
            scene.appendAttribute( Internal::kIDAttribute, string_view( entry._sceneID ) );
            for ( const string& chunkName : entry._listChunk )
            {
                scene.appendChild( Internal::kChunkName, chunkName );
            }
        }
        return document.saveToString();
    }

    bool PackManifestXML::parse( string_view xmlText, string_view sourceName, PackPatchManifest& outManifest )
    {
        using Internal = PackManifestXMLInternal;
        outManifest    = PackPatchManifest{};
        XMLDocument document;
        if ( document.parse( xmlText, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestNot", "Pack patch manifest is not valid XML: %#", document.getLastError() );
            return false;
        }
        const XMLNode root = document.getRoot( Internal::kPatchRoot );
        if ( root.isValid() == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestNo", "Pack patch manifest %# has no <%#> root", sourceName, Internal::kPatchRoot );
            return false;
        }
        auto [params, bParamsRead] = XMLFields::readPropertiesAndReport<PackPatchManifestParams>( root, sourceName );
        if ( bParamsRead == false )
            return false; // 읽기가 원소 · 속성 이름으로 오류를 남겼다
        if ( params._from == params._to )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestGoes", "Pack patch manifest %# goes from build '%#' to itself", sourceName, params._from );
            return false;
        }
        // 패치 팩은 목록 파일과 같은 폴더의 파일이다. 폴더를 벗어나는 이름을 받지 않는다.
        if ( Internal::isPlainFileName( params._pack ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestNames", "Pack patch manifest %# names pack '%#' - it must be a plain file name next to the manifest", sourceName, params._pack );
            return false;
        }
        outManifest._fromBuild      = params._from;
        outManifest._toBuild        = params._to;
        outManifest._packFileName   = params._pack;
        outManifest._indexSHA256Hex = params._indexSHA256;
        outManifest._signatureHex   = params._signature;
        if ( outManifest.validateSignatureText( sourceName ) == false )
            return false;
        for ( XMLNode removed = root.findChild( Internal::kRemovedName ); removed.isValid(); removed = removed.findNextSibling( Internal::kRemovedName ) )
        {
            auto [removedProperties, bRemovedPropertiesRead] = XMLFields::readPropertiesAndReport<PackPathFields>( removed, sourceName );
            if ( bRemovedPropertiesRead == false )
                return false; // 읽기가 원소 · 속성 이름으로 오류를 남겼다
            if ( removedProperties._hash.empty() == false )
            {
                SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestRemovedHash", "Pack patch manifest %#: removed path '%#' carries hash '%#' - a removed path has no content", sourceName,
                                 removedProperties._path, removedProperties._hash );
                return false;
            }
            outManifest._listRemovedPath.push_back( removedProperties._path );
        }
        return true;
    }

    string PackManifestXML::makeText( const PackPatchManifest& manifest )
    {
        using Internal = PackManifestXMLInternal;
        XMLDocument             document;
        const XMLNode           root = document.appendRoot( Internal::kPatchRoot );
        PackPatchManifestParams params;
        params._from = manifest._fromBuild;
        params._to   = manifest._toBuild;
        params._pack = manifest._packFileName;
        if ( manifest._signatureHex.empty() == false )
        {
            params._indexSHA256 = manifest._indexSHA256Hex;
            params._signature   = manifest._signatureHex;
        }
        XMLFields::writeProperties( root, params );
        for ( const string& removedPath : manifest._listRemovedPath )
        {
            PackPathFields removed;
            removed._path = removedPath;
            XMLFields::writeProperties( root.appendChild( Internal::kRemovedName ), removed );
        }
        return document.saveToString();
    }

    bool PackManifestXML::parse( string_view xmlText, string_view sourceName, PackBuildRecord& outRecord )
    {
        using Internal = PackManifestXMLInternal;
        outRecord      = PackBuildRecord{};
        XMLDocument document;
        if ( document.parse( xmlText, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordNot", "Pack build record is not valid XML: %#", document.getLastError() );
            return false;
        }
        const XMLNode root = document.getRoot( Internal::kRecordRoot );
        if ( root.isValid() == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordNo", "Pack build record %# has no <%#> root", sourceName, Internal::kRecordRoot );
            return false;
        }
        auto [params, bParamsRead] = XMLFields::readPropertiesAndReport<PackBuildRecordParams>( root, sourceName );
        if ( bParamsRead == false )
            return false; // 옛 기록(patching 이 없는 것)은 다시 굽는다. 없는 값을 Chain 으로 보지 않는다
        if ( params._patching == Internal::kPatchingChain )
        {
            outRecord._patching = PackPatching::Chain;
        }
        else if ( params._patching == Internal::kPatchingNone )
        {
            outRecord._patching = PackPatching::None;
        }
        else
        {
            SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordPatching", "Pack build record %#: patching '%#' is neither '%#' nor '%#'", sourceName, params._patching, Internal::kPatchingChain, Internal::kPatchingNone );
            return false;
        }
        if ( outRecord._patching == PackPatching::None )
        {
            if ( root.findChild( Internal::kEntryName ).isValid() || params._build.empty() == false )
            {
                SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordPatching2", "Pack build record %#: patching '%#' carries no build number or entries", sourceName, Internal::kPatchingNone );
                return false;
            }
            return true;
        }
        if ( params._build.empty() )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordNoBuild", "Pack build record %#: patching '%#' needs a build number", sourceName, Internal::kPatchingChain );
            return false;
        }
        outRecord._build = params._build;
        unordered_map<string, uint64> mapPathToHash;
        for ( XMLNode entry = root.findChild( Internal::kEntryName ); entry.isValid(); entry = entry.findNextSibling( Internal::kEntryName ) )
        {
            auto [entryParams, bEntryParamsRead] = XMLFields::readPropertiesAndReport<PackPathFields>( entry, sourceName );
            if ( bEntryParamsRead == false )
                return false;
            PackContentEntry content;
            content._path = entryParams._path;
            if ( Hash::tryParseText( entryParams._hash, content._contentHash ) == false )
            {
                SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordHash", "Pack build record %#: '%#' has hash '%#' - need %# hex digits", sourceName, entryParams._path, entryParams._hash,
                                 Hash::kTextDigitCount );
                return false;
            }
            if ( mapPathToHash.emplace( PackContentEntry::makePathKey( content._path ), content._contentHash ).second == false )
            {
                SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordLists", "Pack build record %# lists '%#' twice - cannot tell which content is right", sourceName, entryParams._path );
                return false;
            }
            outRecord._listEntry.push_back( std::move( content ) );
        }
        return true;
    }

    string PackManifestXML::makeText( const PackBuildRecord& record )
    {
        using Internal = PackManifestXMLInternal;
        vector<const PackContentEntry*> listSorted;
        listSorted.reserve( record._listEntry.size() );
        for ( const PackContentEntry& entry : record._listEntry )
        {
            listSorted.push_back( &entry );
        }
        VectorUtil::sort( listSorted, []( const PackContentEntry* pLeft, const PackContentEntry* pRight )
        { return pLeft->_path < pRight->_path; } );
        XMLDocument           document;
        const XMLNode         root = document.appendRoot( Internal::kRecordRoot );
        PackBuildRecordParams params;
        params._patching = record._patching == PackPatching::None ? Internal::kPatchingNone : Internal::kPatchingChain;
        if ( record._patching == PackPatching::Chain )
            params._build = record._build; // 패치를 쓰지 않는 빌드는 번호도 내용 목록도 갖지 않는다
        XMLFields::writeProperties( root, params );
        if ( record._patching == PackPatching::None )
            return document.saveToString();
        for ( const PackContentEntry* pEntry : listSorted )
        {
            PackPathFields entryParams;
            entryParams._path = pEntry->_path;
            entryParams._hash = HexUtil::encodeUint64( pEntry->_contentHash );
            XMLFields::writeProperties( root.appendChild( Internal::kEntryName ), entryParams );
        }
        return document.saveToString();
    }

    bool PackManifestXML::readFolder( const AbsolutePath& packsFolder, PackFolderScan& outScan )
    {
        outScan                          = PackFolderScan{};
        const IContentFileSource& source = IContentFileSource::getCurrent();
        if ( packsFolder.empty() || source.isFolder( packsFolder ) == false )
            return false;

        if ( source.collectFiles( packsFolder, outScan._listFile ) == false )
        {
            // 일부 팩만 마운트하면 빠진 팩의 파일이 아래 팩 판으로 조용히 바뀐다. 아무것도 마운트하지 않는다.
            SW_LOG_ERROR_ID( "PackManager.PackFolderCouldNot", "Pack folder '%#' could not be listed completely - no pack is mounted", packsFolder.str() );
            return false;
        }
        if ( outScan._listFile.empty() )
            return false;
        outScan._packsFolder = packsFolder;

        // 목록을 하나라도 못 읽으면 어느 팩이 미루는 청크 · 패치인지 모르므로 아무것도 마운트하지 않는다.
        for ( const DiskPath& candidatePath : outScan._listFile )
        {
            const string&     candidate = candidatePath.str();
            const string_view fileName  = PathText::getFileNamePart( candidate );
            if ( PackChunkManifest::isFileName( fileName ) )
            {
                // 도메인마다 한 파일이다. 씬이 다른 도메인의 청크를 가리키므로 모두 합친다(같은 청크 · 씬이 두 파일에 있으면 오류).
                string            text;
                PackChunkManifest domainManifest;
                if ( source.readTextFile( candidatePath, text ) == false || parse( text, candidate, domainManifest ) == false ||
                     outScan._chunkManifest.merge( domainManifest, candidate ) == false )
                {
                    SW_LOG_ERROR_ID( "PackManager.ChunkManifestUnreadable", "Pack chunk manifest '%#' could not be read - no pack is mounted", candidate );
                    return false;
                }
            }
            if ( StringUtil::endsWith( candidate, PackPatchManifest::kManifestExtension, TextCase::IgnoreCase ) )
            {
                string text;
                if ( source.readTextFile( candidatePath, text ) == false )
                {
                    SW_LOG_ERROR_ID( "PackManager.PackPatchManifestCould", "Pack patch manifest could not be read: %#", candidate );
                    return false;
                }
                PackPatchManifest manifest;
                if ( parse( text, candidate, manifest ) == false )
                    return false;
                outScan._listPatchManifest.push_back( std::move( manifest ) );
            }
        }
        if ( outScan._listPatchManifest.empty() )
            return true;

        // 패치가 있을 때만 설치된 빌드를 묻는다. 파일이 없으면 비워 두고, 패치를 얹는 마운트가 오류로 멈춘다(`PackManager::mountPackFolder`).
        const DiskPath recordPath = packsFolder.join( PackBuildRecord::kFileName );
        string         recordText;
        if ( source.readTextFile( recordPath, recordText ) == false )
            return true;
        PackBuildRecord record;
        if ( parse( recordText, recordPath.str(), record ) == false )
            return false;
        outScan._installedBuild = std::move( record );
        return true;
    }
} // namespace sw
