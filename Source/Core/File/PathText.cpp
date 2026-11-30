#include "pch.h"

#include "Core/File/PathText.h"

#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Path/PathRules.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    void PathText::splitPath( string_view fullPath, string_view& outDirectoryPath, string_view& outFileName )
    {
        const size_t nameStart = PathRules::findFileNameStart( fullPath );
        outDirectoryPath       = fullPath.substr( 0, nameStart );
        outFileName            = fullPath.substr( nameStart );
    }

    void PathText::getFileNamePart( string_view fullPath, string_view& outFileName )
    {
        outFileName = fullPath.substr( PathRules::findFileNameStart( fullPath ) );
    }

    string PathText::getFileNamePart( string_view fullPath )
    {
        string_view fileView;
        getFileNamePart( fullPath, fileView );
        return string{ fileView };
    }

    void PathText::getDirectoryPart( string_view fullPath, string_view& outDirectoryPath )
    {
        // 루트의 부모는 없다 — 위로 오르는 걸음(`createDirectoryTree` …)이 빈 글에서 멈춘다. 부모가 루트면 루트 구분자를 남긴다(`DiskPath::getParent` 와 한 규칙).
        const size_t parentLength = PathRules::findParentLength( fullPath );
        outDirectoryPath          = parentLength == string_view::npos ? string_view{} : fullPath.substr( 0, parentLength );
    }

    string PathText::getDirectoryPart( string_view fullPath )
    {
        string_view dirView;
        getDirectoryPart( fullPath, dirView );
        return string{ dirView };
    }

    void PathText::getExtension( string_view fileName, string_view& outExtension )
    {
        const size_t dot = PathRules::findExtensionDot( fileName );
        outExtension     = dot == string_view::npos ? string_view{} : fileName.substr( dot );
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

        const size_t start = PathRules::findFileNameStart( fileName );
        const size_t dot   = PathRules::findExtensionDot( fileName );
        if ( dot == string_view::npos )
            return false;

        // 두 단계 이상 접미사(".modifiers.json")는 마지막 점 뒤만 보면 영영 안 맞는다 — 파일 이름이 "." + 접미사로 끝나는지 본다.
        if ( expected.find( '.' ) != string_view::npos )
        {
            const string_view name = fileName.substr( start );
            if ( name.size() <= expected.size() )
                return false;
            const string_view tail = name.substr( name.size() - expected.size() - 1 );
            return tail.front() == '.' && StringUtil::equals( tail.substr( 1 ), expected, TextCase::IgnoreCase );
        }

        const string_view actual = fileName.substr( dot + 1 );
        return StringUtil::equals( actual, expected, TextCase::IgnoreCase );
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

        const size_t dot  = PathRules::findExtensionDot( fileName );
        string_view  base = dot == string_view::npos ? fileName : fileName.substr( 0, dot );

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
        const size_t dot = PathRules::findExtensionDot( fileName );
        outFileName      = dot == string_view::npos ? fileName : fileName.substr( 0, dot );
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
        StringUtil::replaceChar( outResult, PathRules::kNativeSeparator == '/' ? '\\' : '/', PathRules::kNativeSeparator );
        return outResult;
    }

    bool PathText::isSameDiskPath( string_view lhs, string_view rhs )
    {
        return makeComparableDiskPath( lhs ) == makeComparableDiskPath( rhs );
    }

    string PathText::trimTrailingSlashes( string_view path )
    {
        return string{ PathRules::trimTrailingSlashes( path ) };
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

        const string_view r = PathRules::trimTrailingSlashes( root );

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
                                StringUtil::startsWith( pathText, rootText, PathRules::kPathsAreCaseInsensitive ? TextCase::IgnoreCase : TextCase::Exact );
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
        if ( PathRules::kPathsAreCaseInsensitive )
            text = StringUtil::toLower( text.c_str() );
        return ComparableDiskPath{ std::move( text ) };
    }

} // namespace sw
