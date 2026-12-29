#include "pch.h"

#include "Core/File/FileWriteTarget.h"

#include "Core/File/FileUtil.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/File/PlatformFileSystem.h"
#include "Core/Path/PathRules.h"

namespace sw
{
    expected<FileWriteTarget> FileWriteTarget::open( const AbsolutePath& path )
    {
        const string trimmed{ PathRules::trimTrailingSlashes( path.str() ) };
        const string name{ PathUtil::getFileNamePart( trimmed ) };
        if ( path.empty() || name.empty() )
            return unexpected( Error{ Error::Type::InvalidArgument, "a write target needs a file or folder name", path.str() } );

        FileWriteTarget target;
        target._path = path;
        target._name = name;
        // 부모가 없으면 있는 조상까지 오른다. 있는데 열 수 없는 항목(파일 · 끊어진 링크 · 권한)은 거기에 만들면 엉뚱한 자리에 생기니 진다.
        string folder{ PathUtil::getFolderPart( trimmed ) };
        while ( PlatformFileSystem::openHeldFolder( folder, target._folder ) == false )
        {
            PlatformFileSystem::FileStatus status{};
            const string                   parent{ PathUtil::getFolderPart( folder ) };
            const bool                     bExists = PlatformFileSystem::queryStatus( folder, status );
            // 열기와 조회 사이에 다른 스레드가 만든 평범한 폴더는 열 수 없는 항목이 아니다(병렬 임포트 · 쿠킹). 한 번 더 연다.
            const bool bPlainFolder = bExists && status._type == PlatformFileSystem::FileType::Folder && status._bLink == false;
            if ( bPlainFolder && PlatformFileSystem::openHeldFolder( folder, target._folder ) )
                break;
            const bool bBlocked = bExists || status._bLink; // 파일 · 링크 · 권한 없는 폴더가 길을 막는다
            const bool bAtRoot  = parent.empty() || parent == folder;
            if ( bBlocked || bAtRoot )
                return unexpected( Error{ Error::Type::ExternalFailure, "the parent folder of the write target cannot be opened", folder } );
            target._listMissing.insert( target._listMissing.begin(), string{ PathUtil::getFileNamePart( folder ) } );
            folder = parent;
        }

        optional<AbsolutePath> realPath = AbsolutePath::tryMake( target._folder._realPath );
        if ( realPath.has_value() == false )
            return unexpected( Error{ Error::Type::ExternalFailure, "the opened folder has no absolute real path", target._folder._realPath } );
        for ( const string& missing : target._listMissing )
        {
            realPath = realPath->join( missing );
        }
        target._realPath = realPath->join( name );

        const expected<void> allowed = FileWritePolicy::validateWriteAllowed( target );
        if ( allowed.has_value() == false )
            return unexpected( allowed.error() );
        return target;
    }

    FileWriteTarget::FileWriteTarget( FileWriteTarget&& other ) noexcept
        : _path{ std::move( other._path ) }
        , _realPath{ std::move( other._realPath ) }
        , _folder{ std::move( other._folder ) }
        , _listMissing{ std::move( other._listMissing ) }
        , _name{ std::move( other._name ) }
    {
        other._folder._handle = kInvalidNativeFileHandle;
    }

    FileWriteTarget& FileWriteTarget::operator=( FileWriteTarget&& other ) noexcept
    {
        if ( this != &other )
        {
            close();
            _path                 = std::move( other._path );
            _realPath             = std::move( other._realPath );
            _folder               = std::move( other._folder );
            _listMissing          = std::move( other._listMissing );
            _name                 = std::move( other._name );
            other._folder._handle = kInvalidNativeFileHandle;
        }
        return *this;
    }

    FileWriteTarget::~FileWriteTarget()
    {
        close();
    }

    void FileWriteTarget::close()
    {
        PlatformFileSystem::closeHeldFolder( _folder );
    }

    ResolvedFolder ResolvedFolder::resolve( const AbsolutePath& folder )
    {
        ResolvedFolder resolved;
        resolved._path                          = folder;
        const optional<AbsolutePath> realFolder = FileUtil::resolveRealPath( folder ); // 빈 경로 · 끊어진 링크는 풀리지 않는다
        if ( realFolder.has_value() )
            resolved._realPath = *realFolder;
        return resolved;
    }

    bool FileWriteTarget::isUnder( const AbsolutePath& folder, const RootInclusion inclusion ) const
    {
        // 글이 밖이면 폴더를 풀지 않는다(풀기는 폴더를 열어 실제 자리를 읽는다).
        if ( folder.empty() || PathUtil::isPathUnderRoot( folder.str(), _path.str(), inclusion ) == false )
            return false;
        return isUnder( ResolvedFolder::resolve( folder ), inclusion );
    }

    bool FileWriteTarget::isUnder( const ResolvedFolder& folder, const RootInclusion inclusion ) const
    {
        const bool bTextUnder = folder._path.empty() == false && PathUtil::isPathUnderRoot( folder._path.str(), _path.str(), inclusion );
        return bTextUnder && folder._realPath.empty() == false && PathUtil::isPathUnderRoot( folder._realPath.str(), _realPath.str(), inclusion );
    }

    bool FileWriteTarget::canReach( const AbsolutePath& folder, const RootInclusion inclusion ) const
    {
        if ( folder.empty() )
            return false;
        // 글로 이미 닿으면 폴더를 풀지 않는다.
        if ( PathUtil::isPathUnderRoot( folder.str(), _path.str(), inclusion ) || PathUtil::isPathUnderRoot( folder.str(), _realPath.str(), inclusion ) )
            return true;
        return canReach( ResolvedFolder::resolve( folder ), inclusion );
    }

    bool FileWriteTarget::canReach( const ResolvedFolder& folder, const RootInclusion inclusion ) const
    {
        if ( folder._path.empty() )
            return false;
        if ( PathUtil::isPathUnderRoot( folder._path.str(), _path.str(), inclusion ) || PathUtil::isPathUnderRoot( folder._path.str(), _realPath.str(), inclusion ) )
            return true;
        return folder._realPath.empty() == false && PathUtil::isPathUnderRoot( folder._realPath.str(), _realPath.str(), inclusion );
    }

    expected<bool> FileWriteTarget::createMissingParents()
    {
        bool bCreated = false;
        while ( _listMissing.empty() == false )
        {
            const string& missing = _listMissing.front();
            // 다른 스레드가 먼저 만든 것은 실패가 아니다(병렬 쿠킹 · 임포트). 링크 · 파일이면 아래 열기가 진다.
            bCreated = PlatformFileSystem::createChildFolder( _folder, missing ) || bCreated;
            HeldFolder child;
            if ( PlatformFileSystem::openHeldChildFolder( _folder, missing, child ) == false )
                return unexpected( Error{ Error::Type::ExternalFailure, "a missing parent folder could not be created as a plain folder", missing } );
            PlatformFileSystem::closeHeldFolder( _folder );
            _folder = std::move( child );
            _listMissing.erase( _listMissing.begin() );
        }
        return bCreated;
    }
} // namespace sw
