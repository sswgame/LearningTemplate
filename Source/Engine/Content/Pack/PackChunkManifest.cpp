#include "pch.h"

#include "Engine/Content/Pack/PackChunkManifest.h"

#include "Core/File/FileUtil.h"
#include "Core/File/PathText.h"
#include "Core/Log/Logger.h"
#include "Core/Serialization/ByteReader.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/Pack/PackReader.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct PackChunkManifestInternal
        {
            // 파일 안 원소 하나의 최소 바이트(개수를 남은 바이트로 거르는 값). 글은 길이 uint32 하나다.
            static constexpr size_t kStringMinBytes = sizeof( uint32 );
            static constexpr size_t kChunkMinBytes  = kStringMinBytes + sizeof( uint32 );
            static constexpr size_t kPackMinBytes   = kStringMinBytes + sizeof( uint64 ) + 2 * size_t{ kPackDigestSize };
            static constexpr size_t kSceneMinBytes  = kStringMinBytes + sizeof( uint32 );

            /** @brief 청크 팩 하나(이름 · 크기 · 파일 SHA-256 · 색인 SHA-256)를 읽습니다. 모자라면 읽기에 실패가 남는다. */
            static void readPack( ByteReader& reader, PackChunkPackFile& outPack )
            {
                outPack._fileName  = reader.readString();
                outPack._sizeBytes = reader.readUint64();
                (void)reader.readBytes( outPack._sha256._arrByte, kPackDigestSize );      // 모자라면 읽기에 실패가 남고 끝 검사가 본다
                (void)reader.readBytes( outPack._indexSHA256._arrByte, kPackDigestSize ); // 같다
            }

            /** @brief 읽은 청크 @p files 가 쓸 수 있는 꼴인지 봅니다. 팩 이름이 폴더를 벗어나거나 이름 · 팩이 없으면 이유를 남기고 false 입니다. */
            [[nodiscard]] static bool validateChunk( const PackChunkFiles& files, string_view sourceLabel )
            {
                for ( const PackChunkPackFile& pack : files._listPack )
                {
                    if ( PathText::isPlainFileName( pack._fileName ) == false ) // 팩은 목록과 같은 폴더의 파일이다
                    {
                        SW_LOG_ERROR_ID( "PackChunkManifest.PackName", "Pack chunk manifest %#: chunk '%#' names pack '%#' - it must be a plain file name in the pack folder", sourceLabel, files._name, pack._fileName );
                        return false;
                    }
                }
                if ( files._name.empty() || files._listPack.empty() )
                {
                    SW_LOG_ERROR_ID( "PackChunkManifest.EmptyChunk", "Pack chunk manifest %#: a chunk needs a name and at least one pack ('%#')", sourceLabel, files._name );
                    return false;
                }
                return true;
            }

            /** @brief @p uniqueRight 의 원소 가운데 열쇠 @p pKey 가 @p uniqueLeft 에도 있는 첫 원소의 열쇠입니다. 없으면 nullptr 입니다. */
            template <typename TSet, typename T>
            [[nodiscard]] static const string* findSharedKey( const TSet& uniqueLeft, const TSet& uniqueRight, string T::* pKey )
            {
                for ( const T& element : uniqueRight )
                {
                    if ( uniqueLeft.count( string_view{ element.*pKey } ) != 0 )
                        return &( element.*pKey );
                }
                return nullptr;
            }
        };
    } // namespace

    string PackChunkManifest::makeDomainStem( string_view domain )
    {
        string stem = PathText::trimTrailingSlashes( PathText::normalizePath( domain ).str() );
        std::replace( stem.begin(), stem.end(), '/', '_' );
        return stem;
    }

    string PackChunkManifest::makeFileName( string_view domain )
    {
        StringBuilder<constant::buffer::kMax128> builder;
        builder.appendFormat( "%#%#", makeDomainStem( domain ), kExtension );
        return builder.toString();
    }

    bool PackChunkManifest::isFileName( string_view fileName )
    {
        return fileName.size() > kExtension.size() && StringUtil::endsWith( fileName, kExtension, TextCase::IgnoreCase );
    }

    void PackChunkManifest::makeBytes( vector<uint8>& outBytes ) const
    {
        outBytes.clear();
        kFormat.write( outBytes );
        ByteWriter writer{ outBytes };
        writer.writeUint32( static_cast<uint32>( _uniqueChunk.size() ) );
        for ( const PackChunkFiles& files : _uniqueChunk )
        {
            writer.writeString( files._name );
            writer.writeUint32( static_cast<uint32>( files._listPack.size() ) );
            for ( const PackChunkPackFile& pack : files._listPack )
            {
                writer.writeString( pack._fileName );
                writer.writeUint64( pack._sizeBytes );
                writer.writeBytes( pack._sha256._arrByte, kPackDigestSize );
                writer.writeBytes( pack._indexSHA256._arrByte, kPackDigestSize );
            }
        }
        writer.writeUint32( static_cast<uint32>( _uniqueScene.size() ) );
        for ( const PackSceneEntry& entry : _uniqueScene )
        {
            writer.writeString( entry._sceneID );
            writer.writeUint32( static_cast<uint32>( entry._listChunk.size() ) );
            for ( const string& chunkName : entry._listChunk )
            {
                writer.writeString( chunkName );
            }
        }
    }

    bool PackChunkManifest::readFromBytes( const uint8* pData, size_t byteCount, string_view sourceLabel )
    {
        // 지역 목록에 읽고 끝에서 옮긴다. 진 읽기는 이 목록을 그대로 둔다. 바이트가 모자라면 그 자리에서 멈추고 끝 검사(`finish`)가 한 번 알린다.
        using Internal = PackChunkManifestInternal;
        ByteReader reader{ pData, byteCount };
        if ( kFormat.read( reader, sourceLabel ) == false )
            return false;
        PackChunkManifest manifest;
        const uint32      chunkCount = reader.readCount( Internal::kChunkMinBytes );
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount && reader.hasFailed() == false; ++chunkIndex )
        {
            PackChunkFiles files;
            files._name           = reader.readString();
            const bool bPacksRead = reader.readCountedList( files._listPack, Internal::kPackMinBytes, [&reader]( PackChunkPackFile& pack )
            { Internal::readPack( reader, pack ); } );
            if ( bPacksRead == false )
                break;
            if ( Internal::validateChunk( files, sourceLabel ) == false || manifest.addChunk( std::move( files ), sourceLabel ) == false )
                return false;
        }
        const uint32 sceneCount = reader.readCount( Internal::kSceneMinBytes );
        for ( uint32 sceneIndex = 0; sceneIndex < sceneCount && reader.hasFailed() == false; ++sceneIndex )
        {
            // 씬의 청크는 다른 도메인의 청크일 수 있다. 합친 뒤 씬을 열 때 본다(`appendScenePackFiles`).
            PackSceneEntry entry;
            entry._sceneID             = reader.readString();
            const bool bChunkNamesRead = reader.readCountedList( entry._listChunk, Internal::kStringMinBytes, [&reader]( string& chunkName )
            { chunkName = reader.readString(); } );
            if ( bChunkNamesRead == false )
                break;
            if ( manifest.addScene( std::move( entry ), sourceLabel ) == false )
                return false;
        }
        if ( FormatDesc::report( reader.finish(), sourceLabel ) == false )
            return false;
        *this = std::move( manifest );
        return true;
    }

    bool PackChunkManifest::addChunk( PackChunkFiles files, string_view sourceName )
    {
        // 겹치면 넣지 않고 있던 원소를 가리킨다. 로그는 그 원소의 이름을 적는다(넘긴 값은 옮겨졌을 수 있다).
        const auto inserted = _uniqueChunk.insert( std::move( files ) );
        if ( inserted.second == false )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.DuplicateChunk", "Pack chunk manifest %# lists chunk '%#' twice", sourceName, inserted.first->_name );
            return false;
        }
        return true;
    }

    bool PackChunkManifest::addScene( PackSceneEntry entry, string_view sourceName )
    {
        entry._sceneID      = PathText::normalizePath( entry._sceneID ).str();
        const auto inserted = _uniqueScene.insert( std::move( entry ) );
        if ( inserted.second == false )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.DuplicateScene", "Pack chunk manifest %# lists scene '%#' twice", sourceName, inserted.first->_sceneID );
            return false;
        }
        return true;
    }

    bool PackChunkManifest::merge( const PackChunkManifest& other, string_view sourceName )
    {
        // 겹침을 모두 본 뒤에 넣는다. 하나라도 겹치면 이 목록은 그대로다.
        using Internal = PackChunkManifestInternal;
        if ( const string* pDuplicate = Internal::findSharedKey( _uniqueChunk, other._uniqueChunk, &PackChunkFiles::_name ) )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.DuplicateChunk", "Pack chunk manifest %# lists chunk '%#' that another manifest in the folder also lists", sourceName, *pDuplicate );
            return false;
        }
        if ( const string* pDuplicate = Internal::findSharedKey( _uniqueScene, other._uniqueScene, &PackSceneEntry::_sceneID ) )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.DuplicateScene", "Pack chunk manifest %# lists scene '%#' that another manifest in the folder also lists", sourceName, *pDuplicate );
            return false;
        }
        _uniqueChunk.insert( other._uniqueChunk.begin(), other._uniqueChunk.end() );
        _uniqueScene.insert( other._uniqueScene.begin(), other._uniqueScene.end() );
        return true;
    }

    bool PackChunkPackFile::matchesBytes( INetSecurityProvider& provider, const uint8* pData, uint64 size, string_view sourceName ) const
    {
        // 크기를 먼저 본다. 잘린 받기는 요약을 셀 것 없이 거절한다.
        if ( size != _sizeBytes )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.PackSizeMismatch", "Chunk pack '%#' from %# is %# bytes but the chunk manifest says %#", _fileName, sourceName, size, _sizeBytes );
            return false;
        }
        PackDigest digest;
        if ( PackReader::tryComputeDigest( provider, pData, size, digest ) == false || digest != _sha256 )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.PackHashMismatch", "Chunk pack '%#' from %# does not match the SHA-256 in the chunk manifest", _fileName, sourceName );
            return false;
        }
        return true;
    }

    const PackChunkPackFile* PackChunkManifest::findPackFile( string_view packFileName ) const
    {
        // 팩 파일 이름으로 찾는다. 청크마다 팩 몇 개뿐이고 기동 때 팩 하나에, 청크를 마운트할 때 팩 하나에 한 번 묻는다.
        for ( const PackChunkFiles& files : _uniqueChunk )
        {
            for ( const PackChunkPackFile& pack : files._listPack )
            {
                if ( StringUtil::equals( pack._fileName, packFileName, TextCase::IgnoreCase ) )
                    return &pack;
            }
        }
        return nullptr;
    }

    bool PackChunkManifest::appendScenePackFiles( string_view sceneID, vector<PackChunkPackFile>& outListPack ) const
    {
        const string normalized = PathText::normalizePath( sceneID ).str();
        const auto   sceneIter  = _uniqueScene.find( string_view{ normalized } );
        if ( sceneIter == _uniqueScene.end() )
            return true;
        for ( const string& chunkName : sceneIter->_listChunk )
        {
            const auto chunkIter = _uniqueChunk.find( string_view{ chunkName } );
            if ( chunkIter == _uniqueChunk.end() )
            {
                SW_LOG_ERROR_ID( "PackChunkManifest.UnknownChunk", "Scene '%#' needs pack chunk '%#' that no chunk manifest in the pack folder lists - cook its domain again", normalized, chunkName );
                return false;
            }
            outListPack.insert( outListPack.end(), chunkIter->_listPack.begin(), chunkIter->_listPack.end() );
        }
        return true;
    }
} // namespace sw
