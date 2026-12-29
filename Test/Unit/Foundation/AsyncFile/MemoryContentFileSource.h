/**
 * @file MemoryContentFileSource.h
 * @brief 메모리에 든 파일들입니다. 테스트가 경로로 열리지 않는 콘텐츠 소스(APK)를 흉내 낼 때 씁니다.
 * @details 채우기(`addFile`)는 소스를 걸기 전에 끝낸다 — 건 뒤에는 읽기만 하므로 잠금이 없다. 경로는 형식 경로(구분자 `/`)이고 대소문자는 가린다.
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/PathUtil.h"
#include "Core/Path/PathRules.h"

#include "Foundation/AsyncFile/AsyncFileIOSubsystem.h"
#include "Foundation/AsyncFile/IContentFileSource.h"

namespace sw::test
{
    class MemoryContentFileSource final : public IContentFileSource
    {
    public:
        MemoryContentFileSource()
            : _mapFile{}
        {
        }

        /** @brief 파일 하나를 담습니다. 같은 경로면 덮어씁니다. */
        void addFile( const DiskPath& path, vector<uint8> bytes ) { _mapFile[path] = sw::make_shared<vector<uint8>>( std::move( bytes ) ); }

        AsyncFileHandle open( const DiskPath& path ) const override
        {
            const auto it = _mapFile.find( path );
            return it != _mapFile.end() ? AsyncFileHandle::openMemory( it->second, path.str() ) : AsyncFileHandle{};
        }
        bool isFile( const DiskPath& path ) const override { return ContainerUtil::contains( _mapFile, path ); }
        bool isFolder( const DiskPath& path ) const override
        {
            const string folderKey = makeFolderKey( path.str() );
            return ContainerUtil::containsIf( _mapFile, [&folderKey]( const auto& entry )
            { return findUnderFolder( entry.first.str(), folderKey ).empty() == false; } );
        }
        bool collectFiles( const DiskPath& folder, vector<DiskPath>& outListPath ) const override
        {
            const string folderKey = makeFolderKey( folder.str() );
            for ( const auto& [key, pBytes] : _mapFile )
            {
                const string_view rest = findUnderFolder( key.str(), folderKey );
                if ( rest.empty() == false && rest.find( '/' ) == string_view::npos )
                    outListPath.push_back( key );
            }
            return true;
        }
        bool readFile( const DiskPath& path, ByteRange range, vector<uint8>& outBytes ) const override
        {
            const auto it   = _mapFile.find( path );
            uint64     size = 0;
            if ( it == _mapFile.end() || range.tryResolveSize( it->second->size(), size ) == false )
                return false;
            const uint8* pBegin = it->second->data() + range._offset;
            outBytes.assign( pBegin, pBegin + size );
            return true;
        }
        AsyncReadHandle readAsync( AsyncFileIOSubsystem& io, const DiskPath& path, ByteRange range, Priority priority, AsyncReadCompleteDelegate onComplete ) const override
        {
            return io.read( open( path ), range, priority, std::move( onComplete ) ); // 메모리 핸들의 구간 복사
        }

    private:
        /** @brief 폴더 키입니다(끝 구분자를 떼고 `/` 로 맞춘다). */
        static string makeFolderKey( string_view folder ) { return string{ PathRules::trimTrailingSlashes( PathUtil::normalizeSeparators( folder ) ) }; }
        /** @brief @p key 가 @p folderKey 아래(자신은 빼고)에 있으면 그 뒤 글을 돌려줍니다. 아니면 빈 글입니다. */
        static string_view findUnderFolder( string_view key, string_view folderKey )
        {
            string_view rest;
            return PathUtil::tryStripFolderPrefix( key, folderKey, rest ) ? rest : string_view{};
        }

    private:
        map<DiskPath, shared_ptr<const vector<uint8>>> _mapFile; ///< 경로 글 순서라 나열이 실행마다 같다
    };
} // namespace sw::test
