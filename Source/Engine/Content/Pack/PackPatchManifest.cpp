#include "pch.h"

#include "Engine/Content/Pack/PackPatchManifest.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/unordered_map.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Hash/StableHash.h"
#include "Core/Log/Logger.h"
#include "Core/Memory/Memory.h"
#include "Core/Network/Security/INetSecurityProvider.h"
#include "Core/String/StringUtil.h"

#include "Engine/Config/EngineConfig.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"

namespace sw
{
    namespace
    {
        struct PackPatchInternal
        {
            static constexpr const utf8* kRootName      = "PackPatch";
            static constexpr const utf8* kRemovedName   = "Removed";
            static constexpr const utf8* kRecordRoot    = "PackBuild";
            static constexpr const utf8* kEntryName     = "Entry";
            static constexpr const utf8* kPatchingChain = "chain";
            static constexpr const utf8* kPatchingNone  = "none";
            static constexpr int32       kHashDigits    = 16; ///< 내용 해시의 16 진수 자리 수(64 비트)

            /** @brief 16 자리 16 진수 글을 64 비트 값으로 읽습니다. 자리 수나 글자가 틀리면 false 입니다. */
            [[nodiscard]] static bool parseHash( string_view text, uint64& outHash )
            {
                return text.size() == static_cast<size_t>( kHashDigits ) && StringUtil::parseUint64( text, outHash, 16 );
            }

            static string makeHashText( uint64 hash )
            {
                string text;
                HexUtil::appendUint64( text, hash, kHashDigits );
                return text;
            }

            static constexpr const utf8* kPayloadMagic       = "SWPackPatch2";
            static constexpr size_t      kSHA256HexDigits    = static_cast<size_t>( NetSecurityConstant::kSHA256Size ) * 2;
            static constexpr size_t      kSignatureSize      = 64; ///< ES256 은 r ‖ s(각 32 바이트)
            static constexpr size_t      kSignatureHexDigits = kSignatureSize * 2;

            static string toHex( const uint8* pBytes, size_t size ) { return HexUtil::encodeBytes( pBytes, size ); }

            /** @brief 소문자 16 진 글을 바이트로 읽습니다. 홀수 길이나 소문자 16 진이 아닌 글자가 있으면 false 입니다. */
            [[nodiscard]] static bool fromHex( string_view text, vector<uint8>& outBytes )
            {
                // 서명한 글은 소문자 하나로 정한다 — 대문자를 받으면 같은 바이트가 두 글로 서명된다.
                for ( const utf8 letter : text )
                {
                    if ( letter >= 'A' && letter <= 'F' )
                    {
                        outBytes.clear();
                        return false;
                    }
                }
                return HexUtil::decodeBytes( text, outBytes );
            }

            /** @brief 목록의 글 필드에 줄바꿈이 있으면 true 입니다(서명 글의 필드 경계가 흐려진다). */
            static bool hasLineBreakField( const PackPatchManifest& manifest )
            {
                const auto hasBreak = []( const string& text )
                { return text.find_first_of( "\r\n" ) != string::npos; };
                const bool bBuildBreak = hasBreak( manifest._fromBuild ) || hasBreak( manifest._toBuild );
                const bool bPackBreak  = hasBreak( manifest._packFileName ) || hasBreak( manifest._indexSHA256Hex );
                if ( bBuildBreak || bPackBreak )
                    return true;
                for ( const string& removedPath : manifest._listRemovedPath )
                {
                    if ( hasBreak( removedPath ) )
                        return true;
                }
                return false;
            }

            /** @brief 경로 → 내용 해시 표를 만듭니다. 같은 경로가 두 번이면 오류를 남기고 false 입니다. */
            static bool makePathTable( const vector<PackContentEntry>& listEntry, const utf8* pWhich, unordered_map<string, uint64>& outMapPathToHash )
            {
                for ( const PackContentEntry& entry : listEntry )
                {
                    if ( outMapPathToHash.emplace( entry._path, entry._contentHash ).second == false )
                    {
                        SW_LOG_ERROR_ID( "PackPatch.PackDeltaBuildLists", "Pack delta: the %# build lists '%#' twice - cannot tell which content is right", pWhich, entry._path );
                        return false;
                    }
                }
                return true;
            }
        };
    } // namespace

    bool PackDelta::compute( const vector<PackContentEntry>& listBase, const vector<PackContentEntry>& listTarget, PackDelta& outDelta )
    {
        outDelta = PackDelta{};
        unordered_map<string, uint64> mapBase;
        unordered_map<string, uint64> mapTarget;
        if ( PackPatchInternal::makePathTable( listBase, "base", mapBase ) == false || PackPatchInternal::makePathTable( listTarget, "target", mapTarget ) == false )
            return false;
        for ( const PackContentEntry& entry : listTarget )
        {
            const auto baseIt = mapBase.find( entry._path );
            if ( baseIt == mapBase.end() || baseIt->second != entry._contentHash )
                outDelta._listChangedPath.push_back( entry._path );
        }
        for ( const PackContentEntry& entry : listBase )
        {
            if ( mapTarget.find( entry._path ) == mapTarget.end() )
                outDelta._listRemovedPath.push_back( entry._path );
        }
        VectorUtil::sort( outDelta._listChangedPath );
        VectorUtil::sort( outDelta._listRemovedPath );
        return true;
    }

    bool PackPatchManifest::parse( string_view xmlText, string_view sourceName, PackPatchManifest& outManifest )
    {
        outManifest = PackPatchManifest{};
        XMLDocument document;
        if ( document.parse( xmlText, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestNot", "Pack patch manifest is not valid XML: %#", document.getLastError() );
            return false;
        }
        const XMLNode root = document.getRoot( PackPatchInternal::kRootName );
        if ( root.isValid() == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestNo", "Pack patch manifest %# has no <%#> root", sourceName, PackPatchInternal::kRootName );
            return false;
        }
        PackPatchManifestParams params;
        if ( XMLFields::readPropertiesAndReport( root, params, sourceName ) == false )
            return false; // 읽기가 원소 · 속성 이름으로 오류를 남겼다
        if ( params._from == params._to )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestGoes", "Pack patch manifest %# goes from build '%#' to itself", sourceName, params._from );
            return false;
        }
        // 패치 팩은 목록 파일과 같은 폴더의 파일이다 — 폴더를 벗어나는 이름을 받지 않는다.
        const bool bUnsafePackName = params._pack.empty() || params._pack.find_first_of( "/\\" ) != string::npos || params._pack == "..";
        if ( bUnsafePackName )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestNames", "Pack patch manifest %# names pack '%#' - it must be a plain file name next to the manifest", sourceName, params._pack );
            return false;
        }
        // 색인 요약과 서명은 함께 있거나 함께 없다 — 한쪽만 있으면 서명이 무엇을 묶는지 알 수 없다.
        if ( params._indexSHA256.empty() != params._signature.empty() )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestOnly", "Pack patch manifest %# has only one of indexSHA256 and signature - a signed patch needs both", sourceName );
            return false;
        }
        if ( params._indexSHA256.empty() == false )
        {
            vector<uint8> listDecoded;
            if ( params._indexSHA256.size() != PackPatchInternal::kSHA256HexDigits || PackPatchInternal::fromHex( params._indexSHA256, listDecoded ) == false )
            {
                SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestIndexSHA256", "Pack patch manifest %#: indexSHA256 must be %# lowercase hex digits", sourceName, PackPatchInternal::kSHA256HexDigits );
                return false;
            }
            if ( params._signature.size() != PackPatchInternal::kSignatureHexDigits || PackPatchInternal::fromHex( params._signature, listDecoded ) == false )
            {
                SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestSignature", "Pack patch manifest %#: signature must be %# lowercase hex digits", sourceName, PackPatchInternal::kSignatureHexDigits );
                return false;
            }
            outManifest._indexSHA256Hex = params._indexSHA256;
            outManifest._signatureHex   = params._signature;
        }
        outManifest._fromBuild    = params._from;
        outManifest._toBuild      = params._to;
        outManifest._packFileName = params._pack;
        for ( XMLNode removed = root.findChild( PackPatchInternal::kRemovedName ); removed.isValid(); removed = removed.findNextSibling( PackPatchInternal::kRemovedName ) )
        {
            PackPathFields removedProperties;
            if ( XMLFields::readPropertiesAndReport( removed, removedProperties, sourceName ) == false || removedProperties._hash.empty() == false )
                return false;
            outManifest._listRemovedPath.push_back( removedProperties._path );
        }
        return true;
    }

    string PackPatchManifest::makeText( const PackPatchManifest& manifest )
    {
        XMLDocument             document;
        const XMLNode           root = document.appendRoot( PackPatchInternal::kRootName );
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
            XMLFields::writeProperties( root.appendChild( PackPatchInternal::kRemovedName ), removed );
        }
        return document.saveToString();
    }

    uint64 PackContentEntry::computeHash( const vector<uint8>& bytes )
    {
        return HashUtil::computeStringHash64( reinterpret_cast<const utf8*>( bytes.data() ), bytes.size(), false );
    }

    bool PackBuildRecord::parse( string_view xmlText, string_view sourceName, PackBuildRecord& outRecord )
    {
        outRecord = PackBuildRecord{};
        XMLDocument document;
        if ( document.parse( xmlText, sourceName ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordNot", "Pack build record is not valid XML: %#", document.getLastError() );
            return false;
        }
        const XMLNode root = document.getRoot( PackPatchInternal::kRecordRoot );
        if ( root.isValid() == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordNo", "Pack build record %# has no <%#> root", sourceName, PackPatchInternal::kRecordRoot );
            return false;
        }
        PackBuildRecordParams params;
        if ( XMLFields::readPropertiesAndReport( root, params, sourceName ) == false )
            return false; // 옛 기록(patching 이 없는 것)은 다시 굽는다 — 없는 값을 Chain 으로 보지 않는다
        if ( params._patching == PackPatchInternal::kPatchingChain )
            outRecord._patching = PackPatching::Chain;
        else if ( params._patching == PackPatchInternal::kPatchingNone )
            outRecord._patching = PackPatching::None;
        else
        {
            SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordPatching", "Pack build record %#: patching '%#' is neither '%#' nor '%#'", sourceName, params._patching, PackPatchInternal::kPatchingChain, PackPatchInternal::kPatchingNone );
            return false;
        }
        if ( outRecord._patching == PackPatching::None )
        {
            if ( root.findChild( PackPatchInternal::kEntryName ).isValid() || params._build.empty() == false )
            {
                SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordPatching2", "Pack build record %#: patching '%#' carries no build number or entries", sourceName, PackPatchInternal::kPatchingNone );
                return false;
            }
            return true;
        }
        if ( params._build.empty() )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordNoBuild", "Pack build record %#: patching '%#' needs a build number", sourceName, PackPatchInternal::kPatchingChain );
            return false;
        }
        outRecord._build = params._build;
        unordered_map<string, uint64> mapPathToHash;
        for ( XMLNode entry = root.findChild( PackPatchInternal::kEntryName ); entry.isValid(); entry = entry.findNextSibling( PackPatchInternal::kEntryName ) )
        {
            PackPathFields entryParams;
            if ( XMLFields::readPropertiesAndReport( entry, entryParams, sourceName ) == false )
                return false;
            PackContentEntry content;
            content._path = entryParams._path;
            if ( PackPatchInternal::parseHash( entryParams._hash, content._contentHash ) == false )
            {
                SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordHash", "Pack build record %#: '%#' has hash '%#' - need %# hex digits", sourceName, entryParams._path, entryParams._hash,
                                 PackPatchInternal::kHashDigits );
                return false;
            }
            if ( mapPathToHash.emplace( content._path, content._contentHash ).second == false )
            {
                SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordLists", "Pack build record %# lists '%#' twice - cannot tell which content is right", sourceName, entryParams._path );
                return false;
            }
            outRecord._listEntry.push_back( std::move( content ) );
        }
        return true;
    }

    string PackBuildRecord::makeText( const PackBuildRecord& record )
    {
        vector<const PackContentEntry*> listSorted;
        listSorted.reserve( record._listEntry.size() );
        for ( const PackContentEntry& entry : record._listEntry )
        {
            listSorted.push_back( &entry );
        }
        VectorUtil::sort( listSorted, []( const PackContentEntry* pLeft, const PackContentEntry* pRight )
        { return pLeft->_path < pRight->_path; } );
        XMLDocument           document;
        const XMLNode         root = document.appendRoot( PackPatchInternal::kRecordRoot );
        PackBuildRecordParams params;
        params._patching = record._patching == PackPatching::None ? PackPatchInternal::kPatchingNone : PackPatchInternal::kPatchingChain;
        if ( record._patching == PackPatching::Chain )
            params._build = record._build; // 패치를 쓰지 않는 빌드는 번호도 내용 목록도 갖지 않는다
        XMLFields::writeProperties( root, params );
        if ( record._patching == PackPatching::None )
            return document.saveToString();
        for ( const PackContentEntry* pEntry : listSorted )
        {
            PackPathFields entryParams;
            entryParams._path = pEntry->_path;
            entryParams._hash = PackPatchInternal::makeHashText( pEntry->_contentHash );
            XMLFields::writeProperties( root.appendChild( PackPatchInternal::kEntryName ), entryParams );
        }
        return document.saveToString();
    }

    bool PackPatchManifest::orderChainToLatest( string_view installedBuild, const vector<PackPatchManifest>& listManifest, vector<size_t>& outListOrder, string& outLatestBuild )
    {
        outListOrder.clear();
        outLatestBuild = string( installedBuild );
        // 시작 빌드마다 (마지막 패치 번호, 패치 수)를 한 번 색인한다 — 걸음마다 목록 전체를 훑으면 쌓인 패치 수의 제곱이다.
        struct StartInfo
        {
            size_t _lastIndex{ 0 };
            int32  _count{ 0 };
        };
        unordered_map<string, StartInfo> mapStart;
        for ( size_t manifestIndex = 0; manifestIndex < listManifest.size(); ++manifestIndex )
        {
            StartInfo& start = mapStart[listManifest[manifestIndex]._fromBuild];
            start._lastIndex = manifestIndex;
            ++start._count;
        }
        while ( true )
        {
            const auto startIter = mapStart.find( outLatestBuild );
            if ( startIter == mapStart.end() )
                break;
            const size_t nextIndex  = startIter->second._lastIndex;
            const int32  startCount = startIter->second._count;
            if ( startCount > 1 )
            {
                SW_LOG_ERROR_ID( "PackPatch.PackPatchChainForks", "Pack patch chain forks: %# patches start at build '%#'", startCount, outLatestBuild );
                return false;
            }
            if ( outListOrder.size() >= listManifest.size() )
            {
                SW_LOG_ERROR_ID( "PackPatch.PackPatchChainBuild", "Pack patch chain from build '%#' loops back to '%#'", installedBuild, outLatestBuild );
                return false;
            }
            outListOrder.push_back( nextIndex );
            outLatestBuild = listManifest[nextIndex]._toBuild;
        }
        vector<uint8> listReached( listManifest.size(), uint8{ 0 } );
        for ( const size_t manifestIndex : outListOrder )
        {
            listReached[manifestIndex] = 1;
        }
        for ( size_t manifestIndex = 0; manifestIndex < listManifest.size(); ++manifestIndex )
        {
            if ( listReached[manifestIndex] != 0 )
                continue;
            SW_LOG_ERROR_ID( "PackPatch.PackPatchBuildCannot", "Pack patch from build '%#' to '%#' (%#) cannot be reached from the installed build '%#' - a patch in between is missing", listManifest[manifestIndex]._fromBuild,
                             listManifest[manifestIndex]._toBuild, listManifest[manifestIndex]._packFileName, installedBuild );
            return false;
        }
        return true;
    }

    string PackPatchManifest::makeSigningPayload( const PackPatchManifest& manifest )
    {
        // 줄 하나 = `이름=값\n`. `operator+` 대신 append 로 잇는다(sw::string 은 std::string 과 섞어 더하지 않는다).
        string     payload;
        const auto appendLine = [&payload]( string_view name, string_view value )
        {
            payload.append( name );
            payload.append( "=" );
            payload.append( value );
            payload.append( "\n" );
        };
        payload.append( PackPatchInternal::kPayloadMagic );
        payload.append( "\n" );
        appendLine( "from", string_view{ manifest._fromBuild } );
        appendLine( "to", string_view{ manifest._toBuild } );
        appendLine( "pack", string_view{ manifest._packFileName } );
        appendLine( "indexSHA256", string_view{ manifest._indexSHA256Hex } );
        utf8 arrCount[24];
        const auto [pCountEnd, countError] = std::to_chars( arrCount, arrCount + sizeof( arrCount ), manifest._listRemovedPath.size() );
        (void)countError; // 24 칸에 64 비트 십진수가 들어간다
        appendLine( "removedCount", string_view{ arrCount, static_cast<size_t>( pCountEnd - arrCount ) } );
        for ( const string& removedPath : manifest._listRemovedPath )
        {
            appendLine( "removed", string_view{ removedPath } );
        }
        return payload;
    }

    bool PackPatchManifest::sign( INetSecurityProvider& provider, const string& privateKeyPem, const PackDigest& indexDigest, PackPatchManifest& inOutManifest )
    {
        // 서명은 팩 전체가 아니라 색인 구역의 요약에 건다 — 블록 요약이 색인 안에 있어 페이로드도 묶인다. 서명 비용이 팩 크기와 무관하다.
        inOutManifest._indexSHA256Hex = PackPatchInternal::toHex( indexDigest._arrByte, sizeof( indexDigest._arrByte ) );
        inOutManifest._signatureHex.clear();
        if ( PackPatchInternal::hasLineBreakField( inOutManifest ) )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchLineBreak", "Pack patch %# -> %# has a line break in a field - it cannot be signed", inOutManifest._fromBuild, inOutManifest._toBuild );
            return false;
        }
        const string  payload = makeSigningPayload( inOutManifest );
        vector<uint8> listSignature;
        if ( provider.signData( NetSignatureAlgorithm::EcdsaP256Sha256, privateKeyPem, reinterpret_cast<const uint8*>( payload.data() ), static_cast<int32>( payload.size() ), listSignature ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchCouldNot", "Pack patch %# -> %# could not be signed - check the private key is an ES256 (P-256) PKCS#8 PEM", inOutManifest._fromBuild, inOutManifest._toBuild );
            return false;
        }
        if ( listSignature.size() != PackPatchInternal::kSignatureSize )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchSignatureBytes", "Pack patch signature is %# bytes - ES256 gives %#", listSignature.size(), PackPatchInternal::kSignatureSize );
            return false;
        }
        inOutManifest._signatureHex = PackPatchInternal::toHex( listSignature.data(), listSignature.size() );
        return true;
    }

    bool PackPatchManifest::verify( INetSecurityProvider& provider, const NetPublicKey& publicKey, const PackPatchManifest& manifest, string_view sourceName,
                                    PackIndexTrust& outTrust )
    {
        outTrust = PackIndexTrust{};
        if ( manifest._signatureHex.empty() || manifest._indexSHA256Hex.empty() )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestNot2", "Pack patch manifest %# is not signed but a signature is required", sourceName );
            return false;
        }
        if ( publicKey._algorithm != NetSignatureAlgorithm::EcdsaP256Sha256 )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchSigningKey", "Pack patch signing key for %# is not an ES256 (P-256) key", sourceName );
            return false;
        }
        if ( PackPatchInternal::hasLineBreakField( manifest ) )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestLine", "Pack patch manifest %# has a line break in a field", sourceName );
            return false;
        }
        vector<uint8> listIndexDigest;
        if ( PackPatchInternal::fromHex( manifest._indexSHA256Hex, listIndexDigest ) == false || listIndexDigest.size() != kPackDigestSize )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestMalformedIndex", "Pack patch manifest %# has a malformed indexSHA256", sourceName );
            return false;
        }
        vector<uint8> listSignature;
        if ( PackPatchInternal::fromHex( manifest._signatureHex, listSignature ) == false || listSignature.size() != PackPatchInternal::kSignatureSize )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestMalformed", "Pack patch manifest %# has a malformed signature", sourceName );
            return false;
        }
        const string payload = makeSigningPayload( manifest );
        if ( provider.verifySignature( publicKey, reinterpret_cast<const uint8*>( payload.data() ), static_cast<int32>( payload.size() ), listSignature.data(), static_cast<int32>( listSignature.size() ) ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestSignature2", "Pack patch manifest %# signature does not verify with the trusted key", sourceName );
            return false;
        }
        // 팩 바이트는 여기서 읽지 않는다 — 마운트가 여는 핸들로 색인을 이 요약과 견주고, 읽을 때 블록마다 견준다(`PackReader::open`).
        outTrust._pProvider = &provider;
        Memory::copy( outTrust._indexDigest._arrByte, listIndexDigest.data(), kPackDigestSize );
        return true;
    }

    bool PackPatchManifest::orderChain( string_view installedBuild, string_view targetBuild, const vector<PackPatchManifest>& listManifest, vector<size_t>& outListOrder )
    {
        outListOrder.clear();
        string currentBuild{ installedBuild };
        while ( currentBuild != targetBuild )
        {
            if ( outListOrder.size() >= listManifest.size() )
            {
                SW_LOG_ERROR_ID( "PackPatch.PackPatchChainBuild2", "Pack patch chain from build '%#' loops before it reaches '%#'", installedBuild, targetBuild );
                return false;
            }
            size_t nextIndex  = listManifest.size();
            int32  startCount = 0;
            for ( size_t manifestIndex = 0; manifestIndex < listManifest.size(); ++manifestIndex )
            {
                if ( listManifest[manifestIndex]._fromBuild != currentBuild )
                    continue;
                nextIndex = manifestIndex;
                ++startCount;
            }
            if ( startCount != 1 )
            {
                SW_LOG_ERROR_ID( "PackPatch.PackPatchChainPatches", "Pack patch chain: %# patches start at build '%#' (need exactly one to reach '%#')", startCount, currentBuild, targetBuild );
                return false;
            }
            outListOrder.push_back( nextIndex );
            currentBuild = listManifest[nextIndex]._toBuild;
        }
        return true;
    }
} // namespace sw

namespace sw
{
    namespace
    {
        struct PackPatchTrustInternal
        {
            static constexpr size_t kCoordinateHexLength = 64; ///< P-256 좌표 하나(32 바이트)의 16 진 길이

            /** @brief 64 자리 16 진 글을 32 바이트로 풉니다. 길이나 글자가 틀리면 false 입니다. */
            [[nodiscard]] static bool decodeCoordinate( string_view hex, vector<uint8>& outBytes )
            {
                if ( hex.size() != kCoordinateHexLength )
                    return false;
                return HexUtil::decodeBytes( hex, outBytes );
            }
        };
    } // namespace

    PackPatchTrustResult PackPatchTrust::resolve( const EngineConfig& config, PackPatchTrust& outTrust )
    {
        outTrust = PackPatchTrust{};
        if ( config._patchTrustPublicKeyXHex.empty() && config._patchTrustPublicKeyYHex.empty() )
            return PackPatchTrustResult::NotConfigured;
        NetPublicKey publicKey;
        publicKey._algorithm = NetSignatureAlgorithm::EcdsaP256Sha256;
        if ( PackPatchTrustInternal::decodeCoordinate( config._patchTrustPublicKeyXHex, publicKey._x ) == false ||
             PackPatchTrustInternal::decodeCoordinate( config._patchTrustPublicKeyYHex, publicKey._y ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatchTrust.EngineConfigPatchTrustPublicKeyXHexPatchTrustPublicKeyYHex", "Engine config _patchTrustPublicKeyXHex / _patchTrustPublicKeyYHex must both be 64 hex digits (an ES256 P-256 public key) - the pack patch signature requirement is not usable" );
            return PackPatchTrustResult::Invalid;
        }
        // 제공자는 GameFramework 가 프로세스 범위에 공개한 모듈 서브시스템이다 — 범위를 올라가며 인터페이스 타입으로 찾는다.
        INetSecurityProvider* pProvider = engine::findSubsystem<INetSecurityProvider>();
        if ( pProvider == nullptr )
        {
            SW_LOG_ERROR_ID( "PackPatchTrust.PackPatchSignaturesRequired", "Pack patch signatures are required (the engine config holds a public key) but no INetSecurityProvider is published - the GameFramework module was not loaded before the packs were mounted" );
            return PackPatchTrustResult::Invalid;
        }
        outTrust._pProvider = pProvider;
        outTrust._publicKey = std::move( publicKey );
        return PackPatchTrustResult::Ready;
    }
} // namespace sw
