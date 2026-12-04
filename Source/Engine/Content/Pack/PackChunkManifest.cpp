#include "pch.h"

#include "Engine/Content/Pack/PackChunkManifest.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include <algorithm>

namespace sw
{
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

    bool PackChunkManifest::merge( const PackChunkManifest& other, string_view sourceName )
    {
        for ( const PackChunkFiles& files : other._listChunk )
        {
            for ( const PackChunkFiles& existing : _listChunk )
            {
                if ( existing._name == files._name )
                {
                    SW_LOG_ERROR_ID( "PackChunkManifest.DuplicateChunk", "Pack chunk manifest %# lists chunk '%#' that another manifest in the folder also lists", sourceName, files._name );
                    return false;
                }
            }
        }
        for ( const PackSceneEntry& entry : other._listScene )
        {
            for ( const PackSceneEntry& existing : _listScene )
            {
                if ( existing._sceneID == entry._sceneID )
                {
                    SW_LOG_ERROR_ID( "PackChunkManifest.DuplicateScene", "Pack chunk manifest %# lists scene '%#' that another manifest in the folder also lists", sourceName, entry._sceneID );
                    return false;
                }
            }
        }
        _listChunk.insert( _listChunk.end(), other._listChunk.begin(), other._listChunk.end() );
        _listScene.insert( _listScene.end(), other._listScene.begin(), other._listScene.end() );
        VectorUtil::sort( _listChunk, []( const PackChunkFiles& left, const PackChunkFiles& right )
        { return left._name < right._name; } );
        VectorUtil::sort( _listScene, []( const PackSceneEntry& left, const PackSceneEntry& right )
        { return left._sceneID < right._sceneID; } );
        return true;
    }

    bool PackChunkManifest::isDeferredPack( string_view packFileName ) const
    {
        for ( const PackChunkFiles& files : _listChunk )
        {
            for ( const string& name : files._listPackFileName )
            {
                if ( StringUtil::equals( name, packFileName, TextCase::IgnoreCase ) )
                    return true;
            }
        }
        return false;
    }

    bool PackChunkManifest::appendScenePackFiles( string_view sceneID, vector<string>& outListPackFileName ) const
    {
        const string normalized = PathText::normalizePath( sceneID ).str();
        for ( const PackSceneEntry& entry : _listScene )
        {
            if ( entry._sceneID != normalized )
                continue;
            for ( const string& chunkName : entry._listChunk )
            {
                const PackChunkFiles* pFiles = nullptr;
                for ( const PackChunkFiles& files : _listChunk )
                {
                    if ( files._name == chunkName )
                        pFiles = &files;
                }
                if ( pFiles == nullptr )
                {
                    SW_LOG_ERROR_ID( "PackChunkManifest.UnknownChunk", "Scene '%#' needs pack chunk '%#' that no chunk manifest in the pack folder lists - cook its domain again", normalized, chunkName );
                    return false;
                }
                outListPackFileName.insert( outListPackFileName.end(), pFiles->_listPackFileName.begin(), pFiles->_listPackFileName.end() );
            }
            return true;
        }
        return true;
    }
} // namespace sw
