#include "pch.h"

#include "Core/File/BundledContentFileSource.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    BundledContentFileSource::BundledContentFileSource( const IBundledFileReader& reader, const DiskPath& mountRoot, string_view bundledFolder )
        : _reader{ reader }
        , _mountRoot{ mountRoot }
        , _bundledFolder{ PathText::trimTrailingSlashes( PathText::normalizeSeparators( bundledFolder ) ) }
    {
    }

    bool BundledContentFileSource::tryMapToBundledName( string_view path, string_view mountRoot, string_view bundledFolder, string& outBundledName )
    {
        const string key  = PathText::trimTrailingSlashes( PathText::normalizeSeparators( path ) );
        const string root = PathText::trimTrailingSlashes( PathText::normalizeSeparators( mountRoot ) );
        if ( root.empty() || key.compare( 0, root.size(), root ) != 0 )
            return false;
        if ( key.size() == root.size() )
        {
            outBundledName.assign( bundledFolder.data(), bundledFolder.size() );
            return true;
        }
        if ( key[root.size()] != '/' )
            return false; // `<root>x` 는 다른 폴더다
        outBundledName.assign( bundledFolder.data(), bundledFolder.size() );
        outBundledName += key.substr( root.size() );
        return true;
    }

    AsyncFileHandle BundledContentFileSource::open( const DiskPath& path ) const
    {
        string bundledName;
        if ( tryMapToBundledName( path.str(), _mountRoot.str(), _bundledFolder, bundledName ) == false || bundledName == _bundledFolder )
            return AsyncFileHandle{};
        return _reader.open( bundledName );
    }

    bool BundledContentFileSource::isFile( const DiskPath& path ) const
    {
        return open( path ).isValid();
    }

    bool BundledContentFileSource::isFolder( const DiskPath& path ) const
    {
        string bundledName;
        if ( tryMapToBundledName( path.str(), _mountRoot.str(), _bundledFolder, bundledName ) == false )
            return false;
        if ( bundledName == _bundledFolder )
            return true; // 걸린 폴더 자체 — 묶음에 팩이 없어도 폴더는 있다(빈 목록)
        vector<string> listFileName;
        return _reader.collectFileNames( bundledName, listFileName ) && listFileName.empty() == false;
    }

    bool BundledContentFileSource::collectFiles( const DiskPath& folder, vector<DiskPath>& outListPath ) const
    {
        string bundledName;
        if ( tryMapToBundledName( folder.str(), _mountRoot.str(), _bundledFolder, bundledName ) == false )
            return false;
        vector<string> listFileName;
        if ( _reader.collectFileNames( bundledName, listFileName ) == false )
            return false;
        for ( const string& fileName : listFileName )
        {
            outListPath.push_back( folder.join( fileName ) );
        }
        return true;
    }

    bool BundledContentFileSource::readFile( const DiskPath& path, vector<uint8>& outBytes ) const
    {
        const AsyncFileHandle handle = open( path );
        if ( handle.isValid() == false )
            return false;
        // 곧 전부 읽어 덮으니 0 으로 채우지 않는다. 다 읽지 못하면 초기화하지 않은 바이트를 남기지 않게 비운다.
        VectorUtil::resizeForOverwrite( outBytes, static_cast<size_t>( handle.getSize() ) );
        if ( handle.readAt( 0, outBytes.data(), outBytes.size() ) )
            return true;
        outBytes.clear();
        return false;
    }

    bool BundledContentFileSource::readTextFile( const DiskPath& path, string& outText ) const
    {
        vector<uint8> bytes;
        if ( readFile( path, bytes ) == false )
            return false;
        const string_view text = StringUtil::skipUTF8Bom( string_view{ reinterpret_cast<const utf8*>( bytes.data() ), bytes.size() } );
        outText.assign( text.data(), text.size() );
        return true;
    }

    AsyncReadHandle BundledContentFileSource::readFileAsync( AsyncFileIOSubsystem& io, const DiskPath& path, AsyncIOPriority priority, const AsyncReadCompleteDelegate& onComplete ) const
    {
        return io.readRange( open( path ), 0, AsyncFileIOSubsystem::kWholeFile, priority, onComplete );
    }

    AsyncReadHandle BundledContentFileSource::readRangeAsync( AsyncFileIOSubsystem& io, const DiskPath& path, uint64 offset, uint64 size, AsyncIOPriority priority,
                                                              const AsyncReadCompleteDelegate& onComplete ) const
    {
        return io.readRange( open( path ), offset, size, priority, onComplete ); // 묶음 안 무압축 항목의 구간(압축 항목은 `open` 이 거절한다)
    }
} // namespace sw
