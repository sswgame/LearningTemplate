#include "pch.h"

#include "Engine/Data/Content/Pack/PackPatchManifest.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Container/unordered_map.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/File/PathUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/Serialization/ByteReader.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"

#include "Foundation/Network/Security/INetSecurityProvider.h"

namespace sw
{
    namespace
    {
        struct PackPatchManifestInternal
        {
            static constexpr int32 kCountTextCapacity = 24; ///< 64 비트 십진수와 끝 NUL 이 든다

            static constexpr const utf8* kPayloadMagic       = "SWPackPatch2";
            static constexpr size_t      kSHA256HexDigits    = static_cast<size_t>( NetSecurityConstant::kSHA256Size ) * 2;
            static constexpr size_t      kSignatureSize      = 64; ///< ES256 은 r ‖ s(각 32 바이트)
            static constexpr size_t      kSignatureHexDigits = kSignatureSize * 2;
            static constexpr size_t      kStringMinBytes     = sizeof( uint32 );                   ///< 파일 안 글 하나의 최소 바이트(길이 칸)
            static constexpr size_t      kEntryMinBytes      = kStringMinBytes + sizeof( uint64 ); ///< 빌드 기록 항목 하나(경로 · 내용 해시)

            /** @brief 소문자 16 진 글을 바이트로 읽습니다. 홀수 길이나 소문자 16 진이 아닌 글자가 있으면 false 입니다. */
            [[nodiscard]] static bool fromHex( string_view text, vector<uint8>& outBytes )
            {
                // 서명한 글은 소문자 하나로 정한다 — 대문자를 받으면 같은 바이트가 두 글로 서명된다.
                if ( CharUtil::isLowerHexText( text ) == false )
                {
                    outBytes.clear();
                    return false;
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
                return ContainerUtil::containsIf( manifest._listRemovedPath, hasBreak );
            }

            /**
             * @brief 경로 키(`PackContentEntry::makePathKey`) → 내용 해시 표를 만듭니다. 대소문자만 다른 경로도 같은 경로로 보아 두 번이면 오류를 남기고 false 입니다.
             * @param sourceLabel 오류에 적을 목록 이름(빌드 기록 파일 · 차분의 기본 / 목표 빌드)입니다.
             */
            [[nodiscard]] static bool tryMakePathTable( const vector<PackContentEntry>& listEntry, string_view sourceLabel, unordered_map<PathKey, uint64>& outMapPathToHash )
            {
                for ( const PackContentEntry& entry : listEntry )
                {
                    if ( outMapPathToHash.emplace( PackContentEntry::makePathKey( entry._path ), entry._contentHash ).second == false )
                    {
                        SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordLists", "Pack build list %# lists '%#' twice - cannot tell which content is right", sourceLabel, entry._path );
                        return false;
                    }
                }
                return true;
            }

            /**
             * @brief 서명이 거는 글입니다 — 빌드 · 팩 이름 · 팩 해시 · 지운 경로의 수와 목록(줄 단위, 목록 순서 그대로). 서명하는 쪽과 확인하는 쪽이 같은 함수를 쓴다.
             * @details 줄바꿈이 든 값은 필드 경계를 흐리므로 서명과 검증이 먼저 거절한다.
             */
            static string makeSigningPayload( const PackPatchManifest& manifest )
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
                payload.append( PackPatchManifestInternal::kPayloadMagic );
                payload.append( "\n" );
                appendLine( "from", string_view{ manifest._fromBuild } );
                appendLine( "to", string_view{ manifest._toBuild } );
                appendLine( "pack", string_view{ manifest._packFileName } );
                appendLine( "indexSHA256", string_view{ manifest._indexSHA256Hex } );
                utf8 arrCount[PackPatchManifestInternal::kCountTextCapacity];
                // 24 칸에 64 비트 십진수가 들어가므로 오류 코드는 보지 않는다.
                [[maybe_unused]] const auto [pCountEnd, countError] = std::to_chars( arrCount, arrCount + sizeof( arrCount ), manifest._listRemovedPath.size() );
                appendLine( "removedCount", string_view{ arrCount, static_cast<size_t>( pCountEnd - arrCount ) } );
                for ( const string& removedPath : manifest._listRemovedPath )
                {
                    appendLine( "removed", string_view{ removedPath } );
                }
                return payload;
            }
        };
    } // namespace

    PathKey PackContentEntry::makePathKey( string_view path )
    {
        return PathUtil::normalizePath( path );
    }

    bool PackDelta::tryCompute( const vector<PackContentEntry>& listBase, const vector<PackContentEntry>& listTarget, PackDelta& outDelta )
    {
        outDelta = PackDelta{};
        unordered_map<PathKey, uint64> mapBase;
        unordered_map<PathKey, uint64> mapTarget;
        if ( PackPatchManifestInternal::tryMakePathTable( listBase, "base", mapBase ) == false || PackPatchManifestInternal::tryMakePathTable( listTarget, "target", mapTarget ) == false )
            return false;
        for ( const PackContentEntry& entry : listTarget )
        {
            const auto baseIt = mapBase.find( PackContentEntry::makePathKey( entry._path ) );
            if ( baseIt == mapBase.end() || baseIt->second != entry._contentHash )
                outDelta._listChangedPath.push_back( entry._path );
        }
        for ( const PackContentEntry& entry : listBase )
        {
            if ( ContainerUtil::contains( mapTarget, PackContentEntry::makePathKey( entry._path ) ) == false )
                outDelta._listRemovedPath.push_back( entry._path );
        }
        VectorUtil::sort( outDelta._listChangedPath );
        VectorUtil::sort( outDelta._listRemovedPath );
        return true;
    }

    bool PackPatchManifest::validateSignatureText( string_view sourceName ) const
    {
        // 색인 요약과 서명은 함께 있거나 함께 없다. 한쪽만 있으면 서명이 무엇을 묶는지 알 수 없다.
        if ( _indexSHA256Hex.empty() != _signatureHex.empty() )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestOnly", "Pack patch manifest %# has only one of indexSHA256 and signature - a signed patch needs both", sourceName );
            return false;
        }
        if ( _indexSHA256Hex.empty() )
            return true;
        vector<uint8> listDecoded;
        if ( _indexSHA256Hex.size() != PackPatchManifestInternal::kSHA256HexDigits || PackPatchManifestInternal::fromHex( _indexSHA256Hex, listDecoded ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestIndexSHA256", "Pack patch manifest %#: indexSHA256 must be %# lowercase hex digits", sourceName, PackPatchManifestInternal::kSHA256HexDigits );
            return false;
        }
        if ( _signatureHex.size() != PackPatchManifestInternal::kSignatureHexDigits || PackPatchManifestInternal::fromHex( _signatureHex, listDecoded ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestSignature", "Pack patch manifest %#: signature must be %# lowercase hex digits", sourceName, PackPatchManifestInternal::kSignatureHexDigits );
            return false;
        }
        return true;
    }

    void PackPatchManifest::makeBytes( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        kFormat.write( outBytes );
        ByteWriter writer{ outBytes };
        writer.writeString( _fromBuild );
        writer.writeString( _toBuild );
        writer.writeString( _packFileName );
        writer.writeString( _indexSHA256Hex );
        writer.writeString( _signatureHex );
        writer.writeUint32( static_cast<uint32>( _listRemovedPath.size() ) );
        for ( const string& removedPath : _listRemovedPath )
        {
            writer.writeString( removedPath );
        }
    }

    bool PackPatchManifest::readFromBytes( const uint8* pData, size_t byteCount, string_view sourceLabel )
    {
        // 지역 목록에 읽고 끝에서 옮긴다. 진 읽기는 이 목록을 그대로 둔다.
        ByteReader reader{ pData, byteCount };
        if ( kFormat.read( reader, sourceLabel ) == false )
            return false;
        PackPatchManifest manifest;
        manifest._fromBuild      = reader.readString();
        manifest._toBuild        = reader.readString();
        manifest._packFileName   = reader.readString();
        manifest._indexSHA256Hex = reader.readString();
        manifest._signatureHex   = reader.readString();
        (void)reader.readCountedList( manifest._listRemovedPath, PackPatchManifestInternal::kStringMinBytes, [&reader]( string& removedPath )
        { removedPath = reader.readString(); } ); // 실패는 읽기에 남고 끝 검사가 본다
        if ( FormatDesc::report( reader.finish(), sourceLabel ) == false )
            return false;
        if ( manifest._fromBuild == manifest._toBuild )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestGoes", "Pack patch manifest %# goes from build '%#' to itself", sourceLabel, manifest._fromBuild );
            return false;
        }
        // 패치 팩은 목록 파일과 같은 폴더의 파일이다. 폴더를 벗어나는 이름을 받지 않는다.
        if ( PathUtil::isPlainFileName( manifest._packFileName ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestNames", "Pack patch manifest %# names pack '%#' - it must be a plain file name next to the manifest", sourceLabel, manifest._packFileName );
            return false;
        }
        if ( manifest.validateSignatureText( sourceLabel ) == false )
            return false;
        *this = std::move( manifest );
        return true;
    }

    void PackBuildRecord::makeBytes( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        kFormat.write( outBytes );
        ByteWriter writer{ outBytes };
        writer.writeUint8( static_cast<uint8>( _patching ) );
        if ( _patching == PackPatchMode::None )
            return; // 패치를 쓰지 않는 빌드는 번호도 내용 목록도 갖지 않는다
        vector<const PackContentEntry*> listSorted;
        listSorted.reserve( _listEntry.size() );
        for ( const PackContentEntry& entry : _listEntry )
        {
            listSorted.push_back( &entry );
        }
        VectorUtil::sort( listSorted, []( const PackContentEntry* pLeft, const PackContentEntry* pRight )
        { return pLeft->_path < pRight->_path; } );
        writer.writeString( _build );
        writer.writeUint32( static_cast<uint32>( listSorted.size() ) );
        for ( const PackContentEntry* pEntry : listSorted )
        {
            writer.writeString( pEntry->_path );
            writer.writeUint64( pEntry->_contentHash );
        }
    }

    bool PackBuildRecord::readFromBytes( const uint8* pData, size_t byteCount, string_view sourceLabel )
    {
        // 지역 기록에 읽고 끝에서 옮긴다. 진 읽기는 이 기록을 그대로 둔다.
        ByteReader reader{ pData, byteCount };
        if ( kFormat.read( reader, sourceLabel ) == false )
            return false;
        PackBuildRecord record;
        const uint8     patchingByte = reader.readUint8();
        const bool      bKnown       = patchingByte < static_cast<uint8>( PackPatchMode::Count );
        if ( reader.hasFailed() == false && bKnown == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordPatching", "빌드 기록 %# 의 패치 방식 %# 를 모릅니다 — 다시 쿠킹하세요", sourceLabel, patchingByte );
            return false;
        }
        record._patching = static_cast<PackPatchMode>( patchingByte );
        if ( record._patching == PackPatchMode::Chain )
        {
            record._build = reader.readString();
            (void)reader.readCountedList( record._listEntry, PackPatchManifestInternal::kEntryMinBytes, [&reader]( PackContentEntry& entry )
            {
                entry._path        = reader.readString();
                entry._contentHash = reader.readUint64();
            } ); // 실패는 읽기에 남고 끝 검사가 본다
        }
        if ( FormatDesc::report( reader.finish(), sourceLabel ) == false )
            return false;
        if ( record._patching == PackPatchMode::Chain && record._build.empty() )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackBuildRecordNoBuild", "Pack build record %#: patching chain needs a build number", sourceLabel );
            return false;
        }
        unordered_map<PathKey, uint64> mapPathToHash;
        if ( PackPatchManifestInternal::tryMakePathTable( record._listEntry, sourceLabel, mapPathToHash ) == false )
            return false;
        *this = std::move( record );
        return true;
    }

    bool PackPatchManifest::orderChainToLatest( string_view installedBuild, const vector<PackPatchManifest>& listManifest, vector<size_t>& outListOrder, string& outLatestBuild )
    {
        outListOrder.clear();
        outLatestBuild = string( installedBuild );
        // 시작 빌드마다 (마지막 패치 번호, 패치 수)를 한 번 색인한다 — 걸음마다 목록 전체를 훑으면 쌓인 패치 수의 제곱이다.
        struct StartRecord
        {
            size_t _lastIndex{ 0 };
            int32  _count{ 0 };
        };
        unordered_map<string, StartRecord> mapStart;
        for ( size_t manifestIndex = 0; manifestIndex < listManifest.size(); ++manifestIndex )
        {
            StartRecord& start = mapStart[listManifest[manifestIndex]._fromBuild];
            start._lastIndex   = manifestIndex;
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

    bool PackPatchManifest::sign( INetSecurityProvider& provider, string_view privateKeyPEM, const PackDigest& indexDigest, PackPatchManifest& inoutManifest )
    {
        // 서명은 색인 구역의 요약에 건다. 블록 요약이 색인 안에 있어 페이로드도 묶이고, 서명 비용이 팩 크기와 무관하다.
        // 사본에서 만들고 성공해야 넘긴다. 실패한 목록이 "요약만 있고 서명 없는" 꼴(읽기가 거절하는 모양)로 남지 않는다.
        PackPatchManifest signedManifest = inoutManifest;
        signedManifest._indexSHA256Hex   = HexUtil::encodeBytes( indexDigest._arrByte, sizeof( indexDigest._arrByte ) );
        signedManifest._signatureHex.clear();
        if ( PackPatchManifestInternal::hasLineBreakField( signedManifest ) )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchLineBreak", "Pack patch %# -> %# has a line break in a field - it cannot be signed", inoutManifest._fromBuild, inoutManifest._toBuild );
            return false;
        }
        string signatureHex;
        if ( PackSignature::trySign( provider, privateKeyPEM, PackPatchManifestInternal::makeSigningPayload( signedManifest ), signatureHex ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchCouldNot", "Pack patch %# -> %# could not be signed - check the private key is an ES256 (P-256) PKCS#8 PEM", inoutManifest._fromBuild, inoutManifest._toBuild );
            return false;
        }
        signedManifest._signatureHex = std::move( signatureHex );
        inoutManifest                = std::move( signedManifest );
        return true;
    }

    bool PackSignature::trySign( INetSecurityProvider& provider, string_view privateKeyPEM, string_view payload, string& outSignatureHex )
    {
        outSignatureHex.clear();
        if ( payload.size() > static_cast<size_t>( MathUtil::kMaxInt32 ) )
            return false;
        vector<uint8> listSignature;
        if ( provider.signData( NetSignatureAlgorithm::EcdsaP256Sha256, privateKeyPEM, reinterpret_cast<const uint8*>( payload.data() ), static_cast<int32>( payload.size() ), listSignature ) == false )
            return false;
        if ( listSignature.size() != PackPatchManifestInternal::kSignatureSize )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchSignatureBytes", "Pack list signature is %# bytes - ES256 gives %#", listSignature.size(), PackPatchManifestInternal::kSignatureSize );
            return false;
        }
        outSignatureHex = HexUtil::encodeBytes( listSignature.data(), listSignature.size() );
        return true;
    }

    PackSignatureResult PackSignature::verify( const NetSecurityProviderRef& provider, const NetPublicKey& publicKey, string_view payload, string_view signatureHex )
    {
        if ( publicKey._algorithm != NetSignatureAlgorithm::EcdsaP256Sha256 )
            return PackSignatureResult::WrongKey;
        vector<uint8> listSignature;
        if ( signatureHex.size() != PackPatchManifestInternal::kSignatureHexDigits || PackPatchManifestInternal::fromHex( signatureHex, listSignature ) == false )
            return PackSignatureResult::Malformed;
        if ( payload.size() > static_cast<size_t>( MathUtil::kMaxInt32 ) )
            return PackSignatureResult::Mismatch;
        const NetSecurityProviderRef::ScopedAccess access{ provider };
        if ( access.get() == nullptr )
            return PackSignatureResult::ProviderRetired;
        const bool bVerified = access.get()->verifySignature( publicKey, reinterpret_cast<const uint8*>( payload.data() ), static_cast<int32>( payload.size() ), listSignature.data(), static_cast<int32>( listSignature.size() ) );
        return bVerified ? PackSignatureResult::Verified : PackSignatureResult::Mismatch;
    }

    optional<PackIndexTrust> PackPatchManifest::verify( const NetSecurityProviderRef& provider, const NetPublicKey& publicKey, const PackPatchManifest& manifest, string_view sourceName )
    {
        if ( manifest._signatureHex.empty() || manifest._indexSHA256Hex.empty() )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestNot2", "Pack patch manifest %# is not signed but a signature is required", sourceName );
            return nullopt;
        }
        if ( PackPatchManifestInternal::hasLineBreakField( manifest ) )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestLine", "Pack patch manifest %# has a line break in a field", sourceName );
            return nullopt;
        }
        vector<uint8> listIndexDigest;
        if ( PackPatchManifestInternal::fromHex( manifest._indexSHA256Hex, listIndexDigest ) == false || listIndexDigest.size() != kPackDigestSize )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestMalformedIndex", "Pack patch manifest %# has a malformed indexSHA256", sourceName );
            return nullopt;
        }
        const PackSignatureResult check = PackSignature::verify( provider, publicKey, PackPatchManifestInternal::makeSigningPayload( manifest ), manifest._signatureHex );
        if ( check == PackSignatureResult::WrongKey )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchSigningKey", "Pack patch signing key for %# is not an ES256 (P-256) key", sourceName );
            return nullopt;
        }
        if ( check == PackSignatureResult::ProviderRetired )
        {
            SW_LOG_ERROR_ID( "PackPatch.TrustProviderRetired", "Pack patch manifest %# cannot be checked - the crypto provider is gone", sourceName );
            return nullopt;
        }
        if ( check == PackSignatureResult::Malformed )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestMalformed", "Pack patch manifest %# has a malformed signature", sourceName );
            return nullopt;
        }
        if ( check != PackSignatureResult::Verified )
        {
            SW_LOG_ERROR_ID( "PackPatch.PackPatchManifestSignature2", "Pack patch manifest %# signature does not verify with the trusted key", sourceName );
            return nullopt;
        }
        // 팩 바이트는 여기서 읽지 않는다. 마운트가 여는 핸들로 색인을 이 요약과 견주고, 읽을 때 블록마다 견준다(`PackReader::open`).
        PackDigest indexDigest;
        Memory::copy( indexDigest._arrByte, listIndexDigest.data(), kPackDigestSize );
        return PackIndexTrust{ provider, indexDigest };
    }

    optional<PackPatchTrust> PackPatchTrust::resolve( string_view publicKeyXHex, string_view publicKeyYHex )
    {
        NetPublicKey publicKey;
        publicKey._algorithm = NetSignatureAlgorithm::EcdsaP256Sha256;
        if ( NetPublicKey::tryDecodeP256Coordinate( publicKeyXHex, publicKey._x ) == false ||
             NetPublicKey::tryDecodeP256Coordinate( publicKeyYHex, publicKey._y ) == false )
        {
            SW_LOG_ERROR_ID( "PackPatchTrust.EngineConfigPatchTrustPublicKeyXHexPatchTrustPublicKeyYHex", "Engine config _patchTrustPublicKeyXHex / _patchTrustPublicKeyYHex must both be 64 hex digits (an ES256 P-256 public key) - the pack patch signature requirement is not usable" );
            return nullopt;
        }
        // 제공자는 GameFramework 가 프로세스 범위에 공개한 모듈 서브시스템이다 — 범위를 올라가며 인터페이스 타입으로 찾는다.
        INetSecurityProvider* pProvider = engine::EngineScopeUtil::findSubsystem<INetSecurityProvider>();
        if ( pProvider == nullptr )
        {
            SW_LOG_ERROR_ID( "PackPatchTrust.PackPatchSignaturesRequired", "Pack patch signatures are required (the engine config holds a public key) but no INetSecurityProvider is published - the GameFramework module was not loaded before the packs were mounted" );
            return nullopt;
        }
        return PackPatchTrust{ *pProvider, std::move( publicKey ) };
    }
} // namespace sw
