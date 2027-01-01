#include "pch.h"

#include "Foundation/AsyncFile/IContentFileSource.h"

#include "Core/File/FileUtil.h"
#include "Core/Path/PathRules.h"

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

    optional<uint64> DiskContentFileSource::findFileSize( const DiskPath& path ) const
    {
        FileStat stat{};
        return FileUtil::tryGetFileStat( path, stat ) ? optional<uint64>{ stat._sizeBytes } : nullopt;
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

    AsyncReadHandle DiskContentFileSource::readAsync( AsyncFileIOSubsystem& io, const DiskPath& path, ByteRange range, Priority priority, AsyncReadCompleteDelegate onComplete ) const
    {
        return io.read( path, range, priority, std::move( onComplete ) ); // 파일 열기는 백엔드 스레드가 한다
    }
} // namespace sw
