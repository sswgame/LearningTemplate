#include "pch.h"

#include "Core/File/MappedFile.h"

#include "Core/File/PlatformFileUtil.h"

namespace sw
{
    MappedFile::~MappedFile()
    {
        PlatformFileUtil::unmapNativeFile( _pBytes, _size );
    }

    MappedFile::MappedFile( MappedFile&& other ) noexcept
        : _pBytes{ std::exchange( other._pBytes, nullptr ) }
        , _size{ std::exchange( other._size, 0 ) }
    {
    }

    MappedFile& MappedFile::operator=( MappedFile&& other ) noexcept
    {
        if ( this != &other )
        {
            PlatformFileUtil::unmapNativeFile( _pBytes, _size );
            _pBytes = std::exchange( other._pBytes, nullptr );
            _size   = std::exchange( other._size, 0 );
        }
        return *this;
    }

    expected<MappedFile> MappedFile::open( const DiskPath& path )
    {
        const NativeFileHandle handle = PlatformFileUtil::openNativeFileForRead( path );
        const int64            size   = PlatformFileUtil::getNativeFileSize( handle );
        MappedFile             mapped;
        if ( size > 0 )
        {
            mapped._pBytes = PlatformFileUtil::mapNativeFile( handle, static_cast<size_t>( size ) );
            mapped._size   = mapped._pBytes != nullptr ? static_cast<size_t>( size ) : 0;
        }
        PlatformFileUtil::closeNativeFile( handle );
        if ( mapped._pBytes == nullptr )
        {
            SW_LOG_ERROR_ID( "MappedFile.CouldNotMap", "파일을 메모리에 비추지 못했다(크기 %#): %#", size, path.str() );
            return unexpected( Error{ Error::Type::ExternalFailure, "MappedFile::open", path.str() } );
        }
        PlatformFileUtil::recordFileOpenedForRead( path, 0 ); // 바이트는 만질 때 OS 가 읽는다
        return mapped;
    }
} // namespace sw
