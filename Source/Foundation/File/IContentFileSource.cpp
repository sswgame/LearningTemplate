#include "pch.h"

#include "Foundation/File/IContentFileSource.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        const IContentFileSource* s_pContentFileSource = nullptr;

        struct ContentFileSourceInternal
        {
            /** @brief 메모리 소스의 폴더 키입니다(끝 구분자를 떼고 `/` 로 맞춘다). */
            static string makeFolderKey( string_view folder )
            {
                return PathText::trimTrailingSlashes( PathText::normalizeSeparators( folder ) );
            }

            /** @brief @p key 가 @p folderKey 아래에 있으면 그 뒤 글을 돌려줍니다. 아니면 빈 글입니다. */
            static string_view findUnderFolder( string_view key, string_view folderKey )
            {
                const bool bLongEnough  = key.size() > folderKey.size() + 1;
                const bool bUnderFolder = bLongEnough && key.compare( 0, folderKey.size(), folderKey ) == 0 && key[folderKey.size()] == '/';
                if ( bUnderFolder == false )
                    return {};
                return key.substr( folderKey.size() + 1 );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    AsyncFileHandle DiskContentFileSource::open( const DiskPath& path ) const
    {
        return AsyncFileHandle::open( path );
    }

    bool DiskContentFileSource::isFile( const DiskPath& path ) const
    {
        return FileUtil::isRegularFile( path );
    }

    bool DiskContentFileSource::isFolder( const DiskPath& path ) const
    {
        return FileUtil::isFolder( path );
    }

    bool DiskContentFileSource::collectFiles( const DiskPath& folder, vector<DiskPath>& outListPath ) const
    {
        vector<DiskPath> listPath;
        const bool       bWalked = FileUtil::collectFiles( folder, {}, listPath, ScanDepth::TopOnly );
        outListPath.insert( outListPath.end(), listPath.begin(), listPath.end() );
        return bWalked;
    }

    bool DiskContentFileSource::readFile( const DiskPath& path, ByteRange range, vector<uint8>& outBytes ) const
    {
        return FileUtil::readFile( path, outBytes, range ).has_value();
    }

    bool DiskContentFileSource::readTextFile( const DiskPath& path, string& outText ) const
    {
        return FileUtil::readTextFile( path, outText ).has_value();
    }

    AsyncReadHandle DiskContentFileSource::readAsync( AsyncFileIOSubsystem& io, const DiskPath& path, ByteRange range, Priority priority, const AsyncReadCompleteDelegate& onComplete ) const
    {
        return io.read( path, range, priority, onComplete ); // 파일 열기는 백엔드 스레드가 한다
    }
} // namespace sw

namespace sw
{
    MemoryContentFileSource::MemoryContentFileSource()
        : _mapFile{}
    {
    }

    void MemoryContentFileSource::addFile( const DiskPath& path, vector<uint8> bytes )
    {
        _mapFile[path] = sw::make_shared<vector<uint8>>( std::move( bytes ) );
    }

    AsyncFileHandle MemoryContentFileSource::open( const DiskPath& path ) const
    {
        const auto it = _mapFile.find( path );
        return it != _mapFile.end() ? AsyncFileHandle::openMemory( it->second, path.str() ) : AsyncFileHandle{};
    }

    bool MemoryContentFileSource::isFile( const DiskPath& path ) const
    {
        return _mapFile.find( path ) != _mapFile.end();
    }

    bool MemoryContentFileSource::isFolder( const DiskPath& path ) const
    {
        const string folderKey = ContentFileSourceInternal::makeFolderKey( path.str() );
        for ( const auto& [key, pBytes] : _mapFile )
        {
            if ( ContentFileSourceInternal::findUnderFolder( key.str(), folderKey ).empty() == false )
                return true;
        }
        return false;
    }

    bool MemoryContentFileSource::collectFiles( const DiskPath& folder, vector<DiskPath>& outListPath ) const
    {
        const string folderKey = ContentFileSourceInternal::makeFolderKey( folder.str() );
        for ( const auto& [key, pBytes] : _mapFile )
        {
            const string_view rest = ContentFileSourceInternal::findUnderFolder( key.str(), folderKey );
            if ( rest.empty() == false && rest.find( '/' ) == string_view::npos )
                outListPath.push_back( key );
        }
        return true;
    }

    bool MemoryContentFileSource::readFile( const DiskPath& path, ByteRange range, vector<uint8>& outBytes ) const
    {
        const auto it   = _mapFile.find( path );
        uint64     size = 0;
        if ( it == _mapFile.end() || range.resolveSize( it->second->size(), size ) == false )
            return false;
        const uint8* pBegin = it->second->data() + range._offset;
        outBytes.assign( pBegin, pBegin + size );
        return true;
    }

    bool MemoryContentFileSource::readTextFile( const DiskPath& path, string& outText ) const
    {
        const auto it = _mapFile.find( path );
        if ( it == _mapFile.end() )
            return false;
        const string_view text = StringUtil::skipUTF8Bom( string_view{ reinterpret_cast<const utf8*>( it->second->data() ), it->second->size() } );
        outText.assign( text.data(), text.size() );
        return true;
    }

    AsyncReadHandle MemoryContentFileSource::readAsync( AsyncFileIOSubsystem& io, const DiskPath& path, ByteRange range, Priority priority, const AsyncReadCompleteDelegate& onComplete ) const
    {
        return io.read( open( path ), range, priority, onComplete ); // 메모리 핸들의 구간 복사
    }
} // namespace sw

namespace sw
{
    const IContentFileSource& IContentFileSource::getCurrent()
    {
        if ( s_pContentFileSource != nullptr )
            return *s_pContentFileSource;
#if defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX )
        static const DiskContentFileSource s_diskSource;
        return s_diskSource;
#elif defined( SW_PLATFORM_ANDROID ) || defined( SW_PLATFORM_WEB )
        // 파일 경로로 열리지 않는 플랫폼이다 — 기동이 소스(AAsset · 내려받은 메모리)를 걸어야 한다. 디스크로 조용히 가지 않는다.
        reportFatalError( "No content file source is bound on this platform" );
#else
    #error "Unsupported platform"
#endif
    }

    const IContentFileSource* IContentFileSource::exchangeCurrent( const IContentFileSource* pSource )
    {
        const IContentFileSource* const pPrevious = s_pContentFileSource;
        s_pContentFileSource                      = pSource;
        return pPrevious;
    }
} // namespace sw
