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
            /** @brief 열쇠 @p pKey 순 목록에서 @p key 가 들어갈 첫 자리입니다. */
            template <typename T>
            static auto lowerBound( const vector<T>& list, string T::* pKey, string_view key )
            {
                return std::lower_bound( list.begin(), list.end(), key, [pKey]( const T& element, string_view value )
                { return string_view{ element.*pKey } < value; } );
            }

            /** @brief 열쇠 @p pKey 가 @p key 인 원소입니다. 없으면 nullptr 입니다. */
            template <typename T>
            static const T* findByKey( const vector<T>& list, string T::* pKey, string_view key )
            {
                const auto iter = lowerBound( list, pKey, key );
                return iter != list.end() && string_view{ ( *iter ).*pKey } == key ? &*iter : nullptr;
            }

            /** @brief 열쇠 순 목록 둘을 @p outMerged 에 열쇠 순으로 합칩니다. 두 목록에 같은 열쇠가 있으면 그 열쇠를, 없으면 nullptr 를 돌려줍니다. */
            template <typename T>
            [[nodiscard]] static const string* mergeByKey( const vector<T>& listLeft, const vector<T>& listRight, string T::* pKey, vector<T>& outMerged )
            {
                outMerged.reserve( listLeft.size() + listRight.size() );
                size_t left  = 0;
                size_t right = 0;
                while ( left < listLeft.size() && right < listRight.size() )
                {
                    const string& leftKey  = listLeft[left].*pKey;
                    const string& rightKey = listRight[right].*pKey;
                    if ( leftKey == rightKey )
                        return &leftKey;
                    outMerged.push_back( leftKey < rightKey ? listLeft[left++] : listRight[right++] );
                }
                outMerged.insert( outMerged.end(), listLeft.begin() + static_cast<ptrdiff_t>( left ), listLeft.end() );
                outMerged.insert( outMerged.end(), listRight.begin() + static_cast<ptrdiff_t>( right ), listRight.end() );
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
        const auto iter = PackChunkManifestInternal::lowerBound( _listChunk, &PackChunkFiles::_name, files._name );
        if ( iter != _listChunk.end() && iter->_name == files._name )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.DuplicateChunk", "Pack chunk manifest %# lists chunk '%#' twice", sourceName, files._name );
            return false;
        }
        _listChunk.insert( iter, std::move( files ) );
        return true;
    }

    bool PackChunkManifest::addScene( PackSceneEntry entry, string_view sourceName )
    {
        entry._sceneID  = PathText::normalizePath( entry._sceneID ).str();
        const auto iter = PackChunkManifestInternal::lowerBound( _listScene, &PackSceneEntry::_sceneID, entry._sceneID );
        if ( iter != _listScene.end() && iter->_sceneID == entry._sceneID )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.DuplicateScene", "Pack chunk manifest %# lists scene '%#' twice", sourceName, entry._sceneID );
            return false;
        }
        _listScene.insert( iter, std::move( entry ) );
        return true;
    }

    bool PackChunkManifest::merge( const PackChunkManifest& other, string_view sourceName )
    {
        using Internal = PackChunkManifestInternal;
        vector<PackChunkFiles> listChunk;
        vector<PackSceneEntry> listScene;
        if ( const string* pDuplicate = Internal::mergeByKey( _listChunk, other._listChunk, &PackChunkFiles::_name, listChunk ) )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.DuplicateChunk", "Pack chunk manifest %# lists chunk '%#' that another manifest in the folder also lists", sourceName, *pDuplicate );
            return false;
        }
        if ( const string* pDuplicate = Internal::mergeByKey( _listScene, other._listScene, &PackSceneEntry::_sceneID, listScene ) )
        {
            SW_LOG_ERROR_ID( "PackChunkManifest.DuplicateScene", "Pack chunk manifest %# lists scene '%#' that another manifest in the folder also lists", sourceName, *pDuplicate );
            return false;
        }
        _listChunk = std::move( listChunk );
        _listScene = std::move( listScene );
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
        for ( const PackChunkFiles& files : _listChunk )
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
        using Internal                   = PackChunkManifestInternal;
        const string          normalized = PathText::normalizePath( sceneID ).str();
        const PackSceneEntry* pEntry     = Internal::findByKey( _listScene, &PackSceneEntry::_sceneID, normalized );
        if ( pEntry == nullptr )
            return true;
        for ( const string& chunkName : pEntry->_listChunk )
        {
            const PackChunkFiles* pFiles = Internal::findByKey( _listChunk, &PackChunkFiles::_name, chunkName );
            if ( pFiles == nullptr )
            {
                SW_LOG_ERROR_ID( "PackChunkManifest.UnknownChunk", "Scene '%#' needs pack chunk '%#' that no chunk manifest in the pack folder lists - cook its domain again", normalized, chunkName );
                return false;
            }
            outListPack.insert( outListPack.end(), pFiles->_listPack.begin(), pFiles->_listPack.end() );
        }
        return true;
    }
} // namespace sw
