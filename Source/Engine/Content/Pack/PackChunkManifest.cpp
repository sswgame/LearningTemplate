#include "pch.h"

#include "Engine/Content/Pack/PackChunkManifest.h"

#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/Pack/PackReader.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct PackChunkManifestInternal
        {
            /** @brief @p setRight 의 원소 가운데 열쇠 @p pKey 가 @p setLeft 에도 있는 첫 원소의 열쇠입니다. 없으면 nullptr 입니다. */
            template <typename TSet, typename T>
            [[nodiscard]] static const string* findSharedKey( const TSet& setLeft, const TSet& setRight, string T::* pKey )
            {
                for ( const T& element : setRight )
                {
                    if ( setLeft.count( string_view{ element.*pKey } ) != 0 )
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
        builder.appendFormat( "%#%#%#", kFilePrefix, makeDomainStem( domain ), kFileSuffix );
        return string( builder.view() );
    }

    bool PackChunkManifest::isFileName( string_view fileName )
    {
        return fileName.size() > kFilePrefix.size() + kFileSuffix.size() && StringUtil::startsWith( fileName, kFilePrefix, TextCase::IgnoreCase ) && StringUtil::endsWith( fileName, kFileSuffix, TextCase::IgnoreCase );
    }

    bool PackChunkManifest::addChunk( PackChunkFiles files, string_view sourceName )
    {
        // 겹치면 넣지 않고 있던 원소를 가리킨다. 로그는 그 원소의 이름을 적는다(넘긴 값은 옮겨졌을 수 있다).
        const auto inserted = _setChunk.insert( std::move( files ) );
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
        const auto inserted = _setScene.insert( std::move( entry ) );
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
        if ( const string* pDuplicate = Internal::findSharedKey( _setChunk, other._setChunk, &PackChunkFiles::_name ) )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.DuplicateChunk", "Pack chunk manifest %# lists chunk '%#' that another manifest in the folder also lists", sourceName, *pDuplicate );
            return false;
        }
        if ( const string* pDuplicate = Internal::findSharedKey( _setScene, other._setScene, &PackSceneEntry::_sceneID ) )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.DuplicateScene", "Pack chunk manifest %# lists scene '%#' that another manifest in the folder also lists", sourceName, *pDuplicate );
            return false;
        }
        _setChunk.insert( other._setChunk.begin(), other._setChunk.end() );
        _setScene.insert( other._setScene.begin(), other._setScene.end() );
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
        for ( const PackChunkFiles& files : _setChunk )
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
        const auto   sceneIter  = _setScene.find( string_view{ normalized } );
        if ( sceneIter == _setScene.end() )
            return true;
        for ( const string& chunkName : sceneIter->_listChunk )
        {
            const auto chunkIter = _setChunk.find( string_view{ chunkName } );
            if ( chunkIter == _setChunk.end() )
            {
                SW_LOG_ERROR_ID( "PackChunkManifest.UnknownChunk", "Scene '%#' needs pack chunk '%#' that no chunk manifest in the pack folder lists - cook its domain again", normalized, chunkName );
                return false;
            }
            outListPack.insert( outListPack.end(), chunkIter->_listPack.begin(), chunkIter->_listPack.end() );
        }
        return true;
    }
} // namespace sw
