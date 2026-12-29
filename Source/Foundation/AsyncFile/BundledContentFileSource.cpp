#include "pch.h"

#include "Foundation/AsyncFile/BundledContentFileSource.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    BundledContentFileSource::BundledContentFileSource( const IBundledFileReader& reader, DiskPath mountRoot, string_view bundledFolder )
        : _reader{ reader }
        , _mountRoot{ std::move( mountRoot ) }
        , _bundledFolder{ string{ PathRules::trimTrailingSlashes( PathUtil::normalizeSeparators( bundledFolder ) ) } }
    {
    }

    bool BundledContentFileSource::tryMapToBundledName( string_view path, string_view mountRoot, string_view bundledFolder, string& outBundledName )
    {
        const string key{ PathRules::trimTrailingSlashes( PathUtil::normalizeSeparators( path ) ) };
        const string root{ PathRules::trimTrailingSlashes( PathUtil::normalizeSeparators( mountRoot ) ) };
        string_view  rest;
        if ( root.empty() || PathUtil::tryStripFolderPrefix( key, root, rest ) == false )
            return false;
        outBundledName.assign( bundledFolder.data(), bundledFolder.size() );
        if ( rest.empty() == false )
        {
            outBundledName += '/';
            outBundledName += rest;
        }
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
        // shortcut: 하위 폴더만 든 폴더 · 빈 폴더는 없는 폴더로 본다. NDK 의 AAssetDir 은 파일 이름만 돌려주고 없는 폴더도 빈 목록으로 열어
        //           둘을 가를 길이 없다(Java AssetManager.list 만 폴더를 준다). 묶음 팩 폴더의 하위 폴더는 이름이 정해진 한 겹(`PackFolderLayout`)이고 파일이 있는 것만 쓴다.
        //           이름을 모르는 하위 폴더를 나열해야 할 때 JNI 목록이나 팩 쿠킹 때 쓴 폴더 목록으로 올린다.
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

    bool BundledContentFileSource::readFile( const DiskPath& path, ByteRange range, vector<uint8>& outBytes ) const
    {
        const AsyncFileHandle handle = open( path );
        uint64                size   = 0;
        if ( handle.isValid() == false || range.tryResolveSize( handle.getSize(), size ) == false )
            return false;
        // 곧 전부 읽어 덮으니 0 으로 채우지 않는다. 다 읽지 못하면 초기화하지 않은 바이트를 남기지 않게 비운다.
        VectorUtil::resizeForOverwrite( outBytes, static_cast<size_t>( size ) );
        if ( size == 0 || handle.readAt( range._offset, outBytes.data(), outBytes.size() ) )
            return true;
        outBytes.clear();
        return false;
    }

    AsyncReadHandle BundledContentFileSource::readAsync( AsyncFileIOSubsystem& io, const DiskPath& path, ByteRange range, Priority priority, AsyncReadCompleteDelegate onComplete ) const
    {
        // 묶음 안 무압축 항목의 구간(압축 항목은 `open` 이 거절한다). 여는 일(AAssetManager 조회 · fd 열기)은 부른 스레드(게임 · 렌더)가 아니라 백엔드 스레드가 한다.
        // 소스는 매니저보다 오래 산다(`AndroidMain`).
        return io.openAndRead( SW_DELEGATE_METHOD( AsyncFileOpenDelegate, &BundledContentFileSource::open, this ), path, range, priority, std::move( onComplete ) );
    }
} // namespace sw
