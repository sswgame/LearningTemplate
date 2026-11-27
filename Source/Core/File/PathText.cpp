#include "pch.h"

#include "Core/File/PathText.h"

#include "Core/File/PlatformFileSystem.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct PathTextInternal
        {
            /** @brief 끝의 구분자를 떼어 낸 뷰입니다(드라이브 루트 `C:/` 는 그대로 — `C:` 는 그 드라이브의 현재 폴더라 다른 경로다). */
            static string_view trimTrailingSeparatorView( string_view path )
            {
                while ( path.size() > 1 && ( path.back() == '/' || path.back() == '\\' ) )
                {
                    if ( path.size() == 3 && path[1] == ':' )
                        break;
                    path.remove_suffix( 1 );
                }
                return path;
            }
        };
    } // namespace

    void PathText::splitPath( string_view fullPath, string_view& outDirectoryPath, string_view& outFileName )
    {
        const size_t found = fullPath.find_last_of( "/\\" );
        if ( found == string_view::npos )
        {
            outDirectoryPath = {};
            outFileName      = fullPath;
            return;
        }
        outDirectoryPath = fullPath.substr( 0, found + 1 );
        outFileName      = fullPath.substr( found + 1 );
    }

    void PathText::getFileNamePart( string_view fullPath, string_view& outFileName )
    {
        if ( fullPath.empty() )
        {
            outFileName = {};
            return;
        }

        const size_t found = fullPath.find_last_of( "/\\" );
        if ( found == string_view::npos )
        {
            outFileName = fullPath;
            return;
        }

        outFileName = fullPath.substr( found + 1 );
    }

    string PathText::getFileNamePart( string_view fullPath )
    {
        string_view fileView;
        getFileNamePart( fullPath, fileView );
        return string{ fileView };
    }

    void PathText::getDirectoryPart( string_view fullPath, string_view& outDirectoryPath )
    {
        if ( fullPath.empty() )
        {
            outDirectoryPath = {};
            return;
        }

        const string_view v = PathTextInternal::trimTrailingSeparatorView( fullPath );

        if ( v.empty() )
        {
            outDirectoryPath = {};
            return;
        }

        const size_t found = v.find_last_of( "/\\" );
        const bool   bRoot = v.size() == 1 || ( v.size() == 3 && v[1] == ':' && found == 2 );
        if ( found == string_view::npos || bRoot )
        {
            outDirectoryPath = {}; // 루트의 부모는 없다 — 위로 오르는 걸음(`createDirectoryTree` …)이 빈 글에서 멈춘다
            return;
        }

        // 부모가 루트면 루트 구분자를 남긴다(`/a` → `/`, `C:/a` → `C:/`) — `trimTrailingSlashes` 와 같은 규칙이다
        const bool bParentIsRoot = found == 0 || ( found == 2 && v[1] == ':' );
        outDirectoryPath         = v.substr( 0, bParentIsRoot ? found + 1 : found );
    }

    string PathText::getDirectoryPart( string_view fullPath )
    {
        string_view dirView;
        getDirectoryPart( fullPath, dirView );
        return string{ dirView };
    }

    void PathText::getExtension( string_view fileName, string_view& outExtension )
    {
        const size_t slash = fileName.find_last_of( "/\\" );
        const size_t start = ( slash == string_view::npos ) ? 0 : slash + 1;
        const size_t dot   = fileName.find_last_of( '.' );
        if ( dot == string_view::npos || dot < start )
        {
            outExtension = {};
            return;
        }
        outExtension = fileName.substr( dot );
    }

    string PathText::getExtension( string_view fileName )
    {
        string_view extView;
        getExtension( fileName, extView );
        return string{ extView };
    }

    bool PathText::hasExtension( string_view fileName, string_view extension )
    {
        if ( extension.empty() || fileName.empty() )
            return false;

        string_view expected = extension;
        if ( expected.front() == '.' )
            expected.remove_prefix( 1 );

        const size_t slash = fileName.find_last_of( "/\\" );
        const size_t start = ( slash == string_view::npos ) ? 0 : slash + 1;
        const size_t dot   = fileName.find_last_of( '.' );
        if ( dot == string_view::npos || dot < start )
            return false;

        // 두 단계 이상 접미사(".modifiers.json")는 마지막 점 뒤만 보면 영영 안 맞는다 — 파일 이름이 "." + 접미사로 끝나는지 본다.
        if ( expected.find( '.' ) != string_view::npos )
        {
            const string_view name = fileName.substr( start );
            if ( name.size() <= expected.size() )
                return false;
            const string_view tail = name.substr( name.size() - expected.size() - 1 );
            return tail.front() == '.' && StringUtil::equals( tail.substr( 1 ), expected, true );
        }

        const string_view actual = fileName.substr( dot + 1 );
        return StringUtil::equals( actual, expected, true );
    }

    bool PathText::hasAnyExtension( string_view fileName, std::initializer_list<string_view> listExtension )
    {
        for ( string_view extension : listExtension )
        {
            if ( hasExtension( fileName, extension ) )
                return true;
        }
        return false;
    }

    string PathText::replaceExtension( string_view fileName, string_view extension )
    {
        if ( fileName.empty() )
            return string( extension );

        const size_t slash = fileName.find_last_of( "/\\" );
        const size_t start = ( slash == string_view::npos ) ? 0 : slash + 1;
        const size_t dot   = fileName.find_last_of( '.' );

        string_view base = fileName;
        if ( dot != string_view::npos && dot >= start )
            base = fileName.substr( 0, dot );

        string_view ext = extension;
        if ( ext.empty() )
            return string( base );

        StringBuilder<constant::buffer::kMax256> sb;
        sb.append( base );
        if ( ext.front() != '.' )
            sb.append( '.' );
        sb.append( ext );
        return string( sb.view() );
    }

    void PathText::removeExtension( string_view fileName, string_view& outFileName )
    {
        if ( fileName.empty() )
        {
            outFileName = {};
            return;
        }

        const size_t slash = fileName.find_last_of( "/\\" );
        const size_t start = ( slash == string_view::npos ) ? 0 : slash + 1;
        const size_t dot   = fileName.find_last_of( '.' );

        if ( dot != string_view::npos && dot >= start )
        {
            outFileName = fileName.substr( 0, dot );
            return;
        }

        outFileName = fileName;
    }

    string PathText::removeExtension( string_view fileName )
    {
        string_view stemView;
        removeExtension( fileName, stemView );
        return string{ stemView };
    }

    bool PathText::isAbsolutePath( string_view path )
    {
        if ( path.empty() )
            return false;

        const bool bHasDriveLetterPrefix = path.size() >= 2 && ( ( 'a' <= path[0] && path[0] <= 'z' ) || ( 'A' <= path[0] && path[0] <= 'Z' ) ) && path[1] == ':';
        if ( bHasDriveLetterPrefix )
            return true;

        return path[0] == '/' || path[0] == '\\';
    }

    PathKey PathText::normalizePath( string_view path )
    {
        string outResult{ path };
        for ( utf8& ch : outResult )
        {
            if ( ch == '\\' )
                ch = '/';
            else
                ch = StringUtil::toLowerChar( ch );
        }
        return PathKey{ std::move( outResult ) };
    }

    string PathText::normalizeSeparators( string_view path )
    {
        string outResult{ path };
        StringUtil::replaceChar( outResult, '\\', '/' );
        return outResult;
    }

    string PathText::toNativeSeparators( string_view path )
    {
        string outResult{ path };
        StringUtil::replaceChar( outResult, PlatformFileSystem::kNativeSeparator == '/' ? '\\' : '/', PlatformFileSystem::kNativeSeparator );
        return outResult;
    }

    bool PathText::isSameDiskPath( string_view lhs, string_view rhs )
    {
        return makeComparableDiskPath( lhs ) == makeComparableDiskPath( rhs );
    }

    string PathText::trimTrailingSlashes( string_view path )
    {
        return string{ PathTextInternal::trimTrailingSeparatorView( path ) };
    }

    string PathText::joinPath( string_view root, string_view relative )
    {
        if ( root.empty() )
            return {};
        if ( AbsolutePath::isStrictAbsolute( root ) )
        {
            SW_LOG_ERROR_ID( "File.JoinDiskPath", "joinPath was given the disk path '%#' - join disk paths with AbsolutePath::join", root );
            return {};
        }

        const string_view r = PathTextInternal::trimTrailingSeparatorView( root );

        if ( relative.empty() )
            return normalizeSeparators( r );

        string_view rel = relative;
        while ( rel.empty() == false && ( rel.front() == '/' || rel.front() == '\\' ) )
        {
            rel.remove_prefix( 1 );
        }

        StringBuilder<constant::buffer::kMax512> sb;
        (void)sb.ensureCapacity( static_cast<uint32>( r.size() + 1 + rel.size() ) ); // 미리 잡기일 뿐이다 — 못 잡으면 append 가 저마다 다시 잡는다
        for ( const utf8 ch : r )
        {
            sb.append( ( ch == '\\' ) ? '/' : ch );
        }

        if ( rel.empty() == false )
        {
            if ( sb.view().empty() == false && sb.view().back() != '/' )
                sb.append( '/' );
            for ( const utf8 ch : rel )
            {
                sb.append( ( ch == '\\' ) ? '/' : ch );
            }
        }

        return string( sb.view() );
    }

    bool PathText::hasParentComponent( string_view path )
    {
        size_t start = 0;
        while ( start <= path.size() )
        {
            size_t end = path.find_first_of( "/\\", start );
            if ( end == string_view::npos )
                end = path.size();
            if ( path.substr( start, end - start ) == ".." )
                return true;
            start = end + 1;
        }
        return false;
    }

    bool PathText::tryMakePathUnderRoot( string_view root, string_view path, string& outRelative )
    {
        if ( hasParentComponent( root ) || hasParentComponent( path ) )
            return false; // 글 비교라 `root/../x` 를 안으로 본다 — 풀지 않고 거절한다(감사 C-18)
        const string rootText   = trimTrailingSlashes( normalizeSeparators( root ) );
        const string pathText   = normalizeSeparators( path );
        const bool   bUnderRoot = rootText.empty() == false && pathText.size() > rootText.size() + 1 && pathText[rootText.size()] == '/' &&
                                StringUtil::startsWith( pathText, rootText, PlatformFileSystem::kPathsAreCaseInsensitive );
        if ( bUnderRoot == false )
            return false;
        outRelative = pathText.substr( rootText.size() + 1 );
        return true;
    }

    bool PathText::isPathUnderRoot( string_view root, string_view path )
    {
        string relative;
        return tryMakePathUnderRoot( root, path, relative );
    }

    bool PathText::isPathAtOrUnderRoot( string_view root, string_view path )
    {
        if ( hasParentComponent( root ) || hasParentComponent( path ) )
            return false; // `tryMakePathUnderRoot` 와 같다
        const ComparableDiskPath rootText = makeComparableDiskPath( root );
        return rootText.empty() == false && makeComparableDiskPath( path ).isAtOrUnderComponent( rootText );
    }

    ComparableDiskPath PathText::makeComparableDiskPath( string_view path )
    {
        string text = trimTrailingSlashes( normalizeSeparators( path ) );
        if ( PlatformFileSystem::kPathsAreCaseInsensitive )
            text = StringUtil::toLower( text.c_str() );
        return ComparableDiskPath{ std::move( text ) };
    }

} // namespace sw
