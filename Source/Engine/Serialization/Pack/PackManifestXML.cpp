#include "pch.h"

#include "Engine/Serialization/Pack/PackManifestXML.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/PathText.h"
#include "Core/Hash/Hash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/Pack/PackChunkManifest.h"
#include "Engine/Content/Pack/PackPatchManifest.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

#include "Foundation/File/IContentFileSource.h"
#include "Foundation/Reflection/ReflectionValidation.h"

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
            static constexpr const utf8* kPatchRoot     = "PackPatch";
            static constexpr const utf8* kRemovedName   = "Removed";
            static constexpr const utf8* kRecordRoot    = "PackBuild";
            static constexpr const utf8* kEntryName     = "Entry";
            static constexpr const utf8* kPatchingChain = "chain";
            static constexpr const utf8* kPatchingNone  = "none";

            /** @brief @p node 아래에 원소가 하나라도 있으면 true 입니다. 글 내용 노드는 세지 않는다(이름 없는 `findChild` 는 글 노드도 준다). */
            [[nodiscard]] static bool hasChildElement( const XMLNode& node )
            {
                for ( XMLNode child = node.findChild(); child.isValid(); child = child.findNextSibling() )
                {
                    if ( child.isElement() )
                        return true;
                }
                return false;
            }

            /**
             * @brief 원소 @p node 의 속성을 `TParams` 로 읽고 자식 원소도 그 형식의 칸인지 봅니다. 모르는 속성 · 자식은 이름과 함께 오류를 남기고 `_bValid` 가 false 입니다.
             * @details 목록 파일은 쿠커 산출물이다. 쿠커가 칸을 더했는데 리더가 모르면 그 칸이 말없이 빠지므로, 다시 구우라는 오류로 멈춘다.
             */
            template <typename TParams>
            [[nodiscard]] static PropertyReadResult<TParams> readElement( const XMLNode& node, string_view sourceName )
            {
                ValidationContext           context( sourceName );
                PropertyReadResult<TParams> result = XMLFields::readProperties<TParams>( node, context );
                result._bValid                     = XMLFields::hasOnlyFieldChildren<TParams>( node, context ) && result._bValid;
                (void)context.report();
                return result;
            }

            /**
             * @brief 서명 채널의 청크 목록을 읽습니다. 파일 바이트 그대로를 옆의 분리 서명(`<목록>.sig`)과 신뢰 키로 확인한 뒤에야 글로 돌려줍니다.
             * @details 확인은 고르기 전에 한다. 서명 없는 목록이 미룰 팩을 정하면 기동 필수 팩을 빼거나 씬이 엉뚱한 청크를 기다리게 할 수 있다.
             *          서명이 없거나 틀리면 이유를 남기고 false 입니다. BOM 은 확인한 바이트에서 뗀다(쿠커는 BOM 없이 쓴다).
             */
            [[nodiscard]] static bool tryReadSignedChunkText( const IContentFileSource& source, const DiskPath& path, const PackPatchTrust& trust, string& outText )
            {
                outText.clear();
                vector<uint8> listByte;
                if ( source.readFile( path, ByteRange::whole(), listByte ) == false )
                    return false;
                const DiskPath signaturePath = path.appendSuffix( PackChunkManifest::kSignatureSuffix );
                string         signatureHex;
                if ( source.isFile( signaturePath ) == false || source.readTextFile( signaturePath, signatureHex ) == false )
                {
                    SW_LOG_ERROR_ID( "PackManager.ChunkManifestUnsigned", "Pack chunk manifest '%#' has no signature '%#' but this build accepts only signed pack lists", path.str(), signaturePath.str() );
                    return false;
                }
                const string_view        payload{ reinterpret_cast<const utf8*>( listByte.data() ), listByte.size() };
                const PackSignatureCheck check = PackSignature::verify( trust.getProvider(), trust.getPublicKey(), payload, signatureHex );
                if ( check != PackSignatureCheck::Verified )
                {
                    const utf8* pReason = check == PackSignatureCheck::Malformed ? "is not 128 lowercase hex digits" : ( check == PackSignatureCheck::WrongKey ? "cannot be checked - the trusted key is not ES256" : "does not verify with the trusted key" );
                    SW_LOG_ERROR_ID( "PackManager.ChunkManifestSignature", "Pack chunk manifest '%#' signature %#", path.str(), pReason );
                    return false;
                }
                const string_view text = StringUtil::skipUTF8Bom( payload );
                outText.assign( text.data(), text.size() );
                return true;
            }

            /** @brief 16 진 64 자를 요약으로 읽습니다. 길이가 다르거나 16 진이 아닌 글자가 있으면 false 입니다. */
            [[nodiscard]] static bool tryParseDigest( string_view text, PackDigest& outDigest )
            {
                vector<uint8> listByte;
                const bool    bDecoded = text.size() == size_t{ kPackDigestSize } * 2 && HexUtil::decodeBytes( text, listByte );
                if ( bDecoded == false || listByte.size() != kPackDigestSize )
                    return false;
                Memory::copy( outDigest._arrByte, listByte.data(), kPackDigestSize );
                return true;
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
        if ( Internal::readElement<PackChunkListShape>( root, sourceName )._bValid == false )
            return false;
        for ( XMLNode chunk = root.findChild( Internal::kChunkName ); chunk.isValid(); chunk = chunk.findNextSibling( Internal::kChunkName ) )
        {
            const PropertyReadResult<PackChunkParams> chunkRead = Internal::readElement<PackChunkParams>( chunk, sourceName );
            if ( chunkRead._bValid == false )
                return false;
            PackChunkFiles files;
            files._name = chunkRead._value._name;
            for ( XMLNode pack = chunk.findChild( Internal::kPackName ); pack.isValid(); pack = pack.findNextSibling( Internal::kPackName ) )
            {
                const string_view packName = pack.getText();
                if ( PathText::isPlainFileName( packName ) == false ) // 팩은 목록과 같은 폴더의 파일이다
                {
                    SW_LOG_ERROR_ID( "PackChunkManifest.PackName", "Pack chunk manifest %#: chunk '%#' names pack '%#' - it must be a plain file name in the pack folder", sourceName, files._name, packName );
                    return false;
                }
                const PropertyReadResult<PackChunkPackParams> packRead = Internal::readElement<PackChunkPackParams>( pack, sourceName );
                if ( packRead._bValid == false )
                    return false;
                // 크기 · SHA-256 은 받은 청크를 견줄 값이고 색인 요약은 서명 채널이 청크를 열 값이라 모두 필수다. 없는 목록을 "견주지 않음" 으로 받지 않는다.
                PackChunkPackFile packFile;
                packFile._fileName          = string( packName );
                const bool bSizeAndHashRead = StringUtil::parseDecimalDigits( packRead._value._size, packFile._sizeBytes ) && Internal::tryParseDigest( packRead._value._sha256, packFile._sha256 );
                if ( bSizeAndHashRead == false || Internal::tryParseDigest( packRead._value._index, packFile._indexSHA256 ) == false )
                {
                    SW_LOG_ERROR_ID( "PackChunkManifest.PackSizeHash", "Pack chunk manifest %#: pack '%#' needs a decimal size and %#-digit hex sha256 and index digests - cook it again", sourceName,
                                     packName, kPackDigestSize * 2 );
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
            const PropertyReadResult<PackSceneParams> sceneRead = Internal::readElement<PackSceneParams>( scene, sourceName );
            if ( sceneRead._bValid == false )
                return false;
            PackSceneEntry entry;
            entry._sceneID = sceneRead._value._id;
            for ( XMLNode chunk = scene.findChild( Internal::kChunkName ); chunk.isValid(); chunk = chunk.findNextSibling( Internal::kChunkName ) )
            {
                // 씬의 `<Chunk>` 는 이름 글 하나다. 속성 · 자식이 붙으면 쿠커가 더한 칸을 이 리더가 모르는 것이다.
                if ( chunk.getFirstAttribute().isValid() || Internal::hasChildElement( chunk ) )
                {
                    SW_LOG_ERROR_ID( "PackChunkManifest.SceneChunkShape", "Pack chunk manifest %#: scene '%#' has a <%#> with attributes or child elements - it holds only a chunk name", sourceName,
                                     entry._sceneID, Internal::kChunkName );
                    return false;
                }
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
            // 속성 이름은 읽기와 같은 반사 칸이 정한다. 쿠커와 리더가 칸 이름을 따로 적지 않는다.
            PackChunkParams chunkParams;
            chunkParams._name   = files._name;
            const XMLNode chunk = root.appendChild( Internal::kChunkName );
            XMLFields::writeProperties( chunk, chunkParams );
            for ( const PackChunkPackFile& pack : files._listPack )
            {
                PackChunkPackParams packParams;
                StringUtil::appendNumber( packParams._size, pack._sizeBytes );
                packParams._sha256 = HexUtil::encodeBytes( pack._sha256._arrByte, kPackDigestSize );
                packParams._index  = HexUtil::encodeBytes( pack._indexSHA256._arrByte, kPackDigestSize );
                XMLFields::writeProperties( chunk.appendChild( Internal::kPackName, pack._fileName ), packParams );
            }
        }
        for ( const PackSceneEntry& entry : manifest.getScenes() )
        {
            PackSceneParams sceneParams;
            sceneParams._id     = entry._sceneID;
            const XMLNode scene = root.appendChild( Internal::kSceneName );
            XMLFields::writeProperties( scene, sceneParams );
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
        auto [params, bParamsRead] = Internal::readElement<PackPatchManifestParams>( root, sourceName );
        if ( bParamsRead == false )
            return false; // 읽기가 원소 · 속성 이름으로 오류를 남겼다
        if ( params._from == params._to )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestGoes", "Pack patch manifest %# goes from build '%#' to itself", sourceName, params._from );
            return false;
        }
        // 패치 팩은 목록 파일과 같은 폴더의 파일이다. 폴더를 벗어나는 이름을 받지 않는다.
        if ( PathText::isPlainFileName( params._pack ) == false )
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
            auto [removedProperties, bRemovedPropertiesRead] = Internal::readElement<PackPathFields>( removed, sourceName );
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
        auto [params, bParamsRead] = Internal::readElement<PackBuildRecordParams>( root, sourceName );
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
            auto [entryParams, bEntryParamsRead] = Internal::readElement<PackPathFields>( entry, sourceName );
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

    bool PackManifestXML::readFolder( const AbsolutePath& packsFolder, const PackPatchTrust* pTrust, PackFolderScan& outScan )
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
                const bool        bRead   = pTrust != nullptr ? PackManifestXMLInternal::tryReadSignedChunkText( source, candidatePath, *pTrust, text ) : source.readTextFile( candidatePath, text );
                const bool        bParsed = bRead && parse( text, candidate, domainManifest );
                if ( bParsed == false || outScan._chunkManifest.merge( domainManifest, candidate ) == false )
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
